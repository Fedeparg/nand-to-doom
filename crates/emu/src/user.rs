//! User mode (SOFTWARE.md §7): run one static user ELF with system calls served by the host.
use crate::elf::Elf;
use crate::machine::{Config, Machine, UserSpace, PRV_U};
use crate::mmu::Access;
use n2d_defs::*;
use std::fs::{File, OpenOptions};
use std::io::{ErrorKind, Read, Seek, SeekFrom, Write};
use std::mem::ManuallyDrop;
use std::os::fd::FromRawFd;
use std::os::unix::fs::{MetadataExt, OpenOptionsExt};

const STACK_BYTES: u32 = 16 << 20;

const EPERM: i32 = 1;
const EIO: i32 = 5;
const EBADF: i32 = 9;
const EFAULT: i32 = 14;
const EINVAL: i32 = 22;
const EMFILE: i32 = 24;
const ENOSYS: i32 = 38;
const ENOENT: i32 = 2;
const MAX_FDS: usize = 256;

/// How the program ended.
#[derive(Debug, PartialEq, Eq)]
pub enum Exit {
    Code(i32),
    /// Signal number and a description, as a kernel would have killed it.
    Killed(i32, String),
    /// The instruction limit was reached.
    Limit,
}

enum Fd {
    Closed,
    /// Standard streams stay owned by the host process.
    Std(ManuallyDrop<File>),
    Host(File),
}

struct Process {
    m: Machine,
    fds: Vec<Fd>,
    brk_min: u32,
    brk: u32,
    low_end: u32,
}

/// Run `image` with `args` (argv, including argv[0]). `ram` bytes hold program, heap and stack.
/// Returns the exit and the number of instructions retired.
pub fn run(image: &[u8], args: &[Vec<u8>], envs: &[Vec<u8>], ram: u32, limit: u64) -> Result<(Exit, u64), String> {
    let elf = Elf::parse(image)?;
    let ram = ram.max(2 * STACK_BYTES).min(0x7000_0000).next_multiple_of(N2D_PAGE_SIZE);
    let mut m = Machine::new(Config { ram_bytes: ram, ..Config::default() }).ok_or("out of host memory")?;
    let low_end = ram - STACK_BYTES;
    let mut top = 0;
    for s in &elf.segments {
        let end = s.vaddr as u64 + s.memsz as u64;
        if s.vaddr < N2D_PAGE_SIZE || end > low_end as u64 {
            return Err(format!("segment at {:#x} is outside the program area", s.vaddr));
        }
        m.load(N2D_RAM_BASE + s.vaddr, s.data)?;
        top = top.max(end as u32);
    }
    let brk = top.next_multiple_of(N2D_PAGE_SIZE);
    // Pages past the break are not mapped, so wild accesses fault as they would under a kernel.
    m.user = Some(UserSpace { low_end: brk, stack_base: N2D_USER_STACK_TOP - STACK_BYTES, trap: None });
    m.prv = PRV_U;
    m.pc = elf.entry;
    let mut p = Process { m, fds: Vec::new(), brk_min: brk, brk, low_end };
    for fd in 0..3 {
        // SAFETY: wrapping the process's own standard descriptors, never closed here.
        p.fds.push(Fd::Std(ManuallyDrop::new(unsafe { File::from_raw_fd(fd) })));
    }
    p.push_stack(args, envs)?;
    let exit = p.run(limit);
    Ok((exit, p.m.retired()))
}

type SysResult = Result<u32, i32>;

fn errno(e: std::io::Error) -> i32 {
    e.raw_os_error().unwrap_or(if e.kind() == ErrorKind::InvalidInput { EINVAL } else { EIO })
}

fn file(fds: &mut [Fd], fd: u32) -> Result<&mut File, i32> {
    match fds.get_mut(fd as usize) {
        Some(Fd::Std(f)) => Ok(f),
        Some(Fd::Host(f)) => Ok(f),
        _ => Err(EBADF),
    }
}

/// Host slice for a user buffer.
fn user_mem(m: &mut Machine, va: u32, len: u32) -> Result<&mut [u8], i32> {
    if len == 0 {
        return Ok(&mut []);
    }
    let first = m.translate(va, Access::Store, 3).map_err(|_| EFAULT)?;
    let last = m.translate(va.checked_add(len - 1).ok_or(EFAULT)?, Access::Store, 3).map_err(|_| EFAULT)?;
    if last.wrapping_sub(first) != len as u64 - 1 {
        return Err(EFAULT); // one end in the heap, the other in the stack
    }
    let start = m.mem.offset(first).ok_or(EFAULT)?;
    Ok(m.host_bytes(start, len as usize))
}

impl Process {
    fn push_stack(&mut self, args: &[Vec<u8>], envs: &[Vec<u8>]) -> Result<(), String> {
        let mut sp = N2D_USER_STACK_TOP;
        let mut pointers = vec![args.len() as u32];
        let bytes: usize = args.iter().chain(envs).map(|s| s.len() + 5).sum();
        if bytes > STACK_BYTES as usize / 4 {
            return Err("argument list too long".into());
        }
        for list in [args, envs] {
            for s in list {
                sp -= s.len() as u32 + 1;
                self.copy_out(sp, s).map_err(|_| "stack")?;
                pointers.push(sp);
            }
            pointers.push(0);
        }
        sp = (sp - pointers.len() as u32 * 4) & !15;
        let words: Vec<u8> = pointers.iter().flat_map(|w| w.to_le_bytes()).collect();
        self.copy_out(sp, &words).map_err(|_| "stack")?;
        self.m.x[2] = sp;
        Ok(())
    }

    fn run(&mut self, limit: u64) -> Exit {
        loop {
            let left = limit.saturating_sub(self.m.retired());
            if left == 0 {
                return Exit::Limit;
            }
            self.m.run(left.min(1 << 30) as u32);
            let Some(trap) = self.m.user.as_mut().unwrap().trap.take() else { continue };
            let (signal, what) = match trap.cause {
                8 => {
                    self.m.pc += 4;
                    let a: [u32; 6] = std::array::from_fn(|i| self.m.x[10 + i]);
                    let number = self.m.x[17];
                    if number == SYS_EXIT || number == SYS_EXIT_GROUP {
                        return Exit::Code((a[0] & 0xff) as i32);
                    }
                    self.m.x[10] = self.syscall(number, a).unwrap_or_else(|e| -e as u32);
                    continue;
                }
                2 => (4, "illegal instruction"),
                3 => (5, "breakpoint"),
                0 | 4 | 6 => (7, "misaligned address"),
                _ => (11, "invalid memory access"),
            };
            return Exit::Killed(signal, format!("{what} at pc {:#010x}, value {:#010x}", self.m.pc, trap.tval));
        }
    }

    fn copy_out(&mut self, va: u32, data: &[u8]) -> Result<(), i32> {
        user_mem(&mut self.m, va, data.len() as u32)?.copy_from_slice(data);
        Ok(())
    }

    fn path(&mut self, va: u32) -> Result<std::path::PathBuf, i32> {
        use std::os::unix::ffi::OsStringExt;
        let mut bytes = Vec::new();
        loop {
            match user_mem(&mut self.m, va.wrapping_add(bytes.len() as u32), 1)?[0] {
                0 => break,
                b => bytes.push(b),
            }
            if bytes.len() > 4095 {
                return Err(36);
            }
        }
        if bytes.is_empty() {
            return Err(ENOENT);
        }
        Ok(std::ffi::OsString::from_vec(bytes).into())
    }

    fn file(&mut self, fd: u32) -> Result<&mut File, i32> {
        file(&mut self.fds, fd)
    }

    /// Only paths relative to the current directory (or absolute) are supported.
    fn at(&self, dir: u32) -> Result<(), i32> {
        if dir as i32 == -100 { Ok(()) } else { Err(EBADF) }
    }

    fn syscall(&mut self, number: u32, a: [u32; 6]) -> SysResult {
        match number {
            SYS_READ | SYS_WRITE => {
                let f = file(&mut self.fds, a[0])?;
                let buf = user_mem(&mut self.m, a[1], a[2])?;
                loop {
                    let r = if number == SYS_READ { f.read(buf) } else { f.write(buf) };
                    match r {
                        Err(e) if e.kind() == ErrorKind::Interrupted => {}
                        r => return r.map(|n| n as u32).map_err(errno),
                    }
                }
            }
            SYS_OPENAT => {
                let path = self.path(a[1])?;
                if !path.is_absolute() {
                    self.at(a[0])?;
                }
                self.open(&path, a[2], a[3])
            }
            SYS_CLOSE => {
                self.file(a[0])?;
                self.fds[a[0] as usize] = Fd::Closed;
                Ok(0)
            }
            SYS_LSEEK => {
                let off = a[1] as i32 as i64;
                let from = match a[2] {
                    0 if off < 0 => return Err(EINVAL),
                    0 => SeekFrom::Start(off as u64),
                    1 => SeekFrom::Current(off),
                    2 => SeekFrom::End(off),
                    _ => return Err(EINVAL),
                };
                self.file(a[0])?.seek(from).map(|p| p as u32).map_err(errno)
            }
            SYS_FSTAT => {
                let meta = self.file(a[0])?.metadata().map_err(errno)?;
                self.stat(a[1], &meta)
            }
            SYS_FSTATAT => {
                let path = self.path(a[1])?;
                if !path.is_absolute() {
                    self.at(a[0])?;
                }
                let meta = std::fs::metadata(path).map_err(errno)?;
                self.stat(a[2], &meta)
            }
            SYS_FTRUNCATE => {
                self.file(a[0])?.set_len(a[1] as u64).map(|_| 0).map_err(errno)
            }
            SYS_UNLINKAT => {
                self.at(a[0])?;
                let path = self.path(a[1])?;
                match a[2] {
                    0 => std::fs::remove_file(path),
                    0x200 => std::fs::remove_dir(path),
                    _ => return Err(EINVAL),
                }
                .map(|_| 0)
                .map_err(errno)
            }
            SYS_CLOCK_GETTIME => {
                let t = match a[0] {
                    0 => std::time::SystemTime::now()
                        .duration_since(std::time::UNIX_EPOCH)
                        .map_err(|_| EPERM)?,
                    // Monotonic time counts instructions, as on the machine.
                    1 => std::time::Duration::from_nanos(
                        (self.m.mtime() as u128 * 1_000_000_000 / self.m.timebase() as u128) as u64,
                    ),
                    _ => return Err(EINVAL),
                };
                let mut b = [0; 16];
                b[..8].copy_from_slice(&t.as_secs().to_le_bytes());
                b[8..12].copy_from_slice(&t.subsec_nanos().to_le_bytes());
                self.copy_out(a[1], &b).map(|_| 0)
            }
            SYS_BRK => {
                if a[0] >= self.brk_min && a[0] <= self.low_end {
                    self.set_brk(a[0]);
                }
                Ok(self.brk)
            }
            _ => Err(ENOSYS),
        }
    }

    fn set_brk(&mut self, brk: u32) {
        let old_end = self.brk.next_multiple_of(N2D_PAGE_SIZE);
        let new_end = brk.next_multiple_of(N2D_PAGE_SIZE);
        if new_end < old_end {
            // Memory given back reads as zero if it is asked for again.
            let _ = user_mem(&mut self.m, new_end, old_end - new_end).map(|m| m.fill(0));
            self.m.tlb.flush_all();
        }
        self.brk = brk;
        self.m.user.as_mut().unwrap().low_end = new_end;
    }

    fn open(&mut self, path: &std::path::Path, flags: u32, mode: u32) -> SysResult {
        let write = match flags & 3 {
            0 => false,
            1 | 2 => true,
            _ => return Err(EINVAL),
        };
        // Generic-Linux flag values equal x86-64's except O_DIRECTORY, which is checked below.
        let mut o = OpenOptions::new();
        o.read(flags & 3 != 1).write(write).mode(mode);
        o.custom_flags((flags & !(3 | 0x10000)) as i32);
        let file = o.open(path).map_err(errno)?;
        if flags & 0x10000 != 0 && !file.metadata().map_err(errno)?.is_dir() {
            return Err(20);
        }
        let slot = match self.fds.iter().position(|f| matches!(f, Fd::Closed)) {
            Some(i) => i,
            None if self.fds.len() < MAX_FDS => {
                self.fds.push(Fd::Closed);
                self.fds.len() - 1
            }
            None => return Err(EMFILE),
        };
        self.fds[slot] = Fd::Host(file);
        Ok(slot as u32)
    }

    /// Write a `struct n2d_stat`.
    fn stat(&mut self, va: u32, m: &std::fs::Metadata) -> SysResult {
        let words = [
            m.dev() as u32, m.ino() as u32, m.mode(), m.nlink() as u32, m.uid(), m.gid(),
            m.rdev() as u32, m.size() as u32, m.blksize() as u32, m.blocks() as u32,
        ];
        let mut b: Vec<u8> = words.iter().flat_map(|w| w.to_le_bytes()).collect();
        for t in [m.atime(), m.mtime(), m.ctime()] {
            b.extend_from_slice(&t.to_le_bytes());
        }
        self.copy_out(va, &b).map(|_| 0)
    }
}
