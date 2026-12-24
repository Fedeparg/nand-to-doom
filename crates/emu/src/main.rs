//! Command line of the emulator. `n2d-emu --help` lists the options.
use n2d_defs::*;
use n2d_emu::elf::Elf;
use n2d_emu::machine::{EVENT_INPUT, EVENT_UART};
use n2d_emu::net::HostAccess;
use n2d_emu::{Config, Machine, Status};
use std::fs::{File, OpenOptions};
use std::io::{BufWriter, IsTerminal, Read, Seek, SeekFrom, Write};
use std::process::{exit, Command, Stdio};
use std::sync::mpsc::{channel, Receiver, RecvTimeoutError, TryRecvError};
use std::time::{Duration, Instant};

const USAGE: &str = "\
usage: n2d-emu [options]              run the whole machine
       n2d-emu --user PROG [ARGS...]  run one user program (options go before --user)

  --rom FILE        boot ROM image (default: jump to RAM)
  --kernel ELF      load an ELF file at its physical addresses
  --load ADDR:FILE  copy a raw file to a physical address
  --disk IMG        disk image; sectors written by the guest go back to the file
  --snapshot        keep disk writes in memory only
  --ram MB          RAM size (default 128; user mode 256)
  --timebase HZ     nominal instructions per second (default 100000000)
  --max-instr N     stop after N ticks of mtime (instructions + idle time; traps count too)
  --trace FILE      write the execution trace (slow)
  --deterministic   fixed clock, standard input not connected
  --net             plug in a network: gateway, DHCP, DNS and a small web server at 10.0.2.2.
                    The guest reaches nothing else unless one of the next two opens it
  --net-host PORT,...  port PORT of 10.0.2.2 is port PORT of the host's 127.0.0.1, TCP and UDP
                    (TCP 80 and UDP 53 and 67 stay built in). Implies --net
  --net-lan         the guest can connect to other machines, as the host would, and resolve their
                    names. Never to the host itself or to link-local addresses. Implies --net.
                    Neither works with --deterministic; --fast has no effect during connections
  --events SCRIPT   scheduled input events, see below
  --screenshot OUT  write the last presented frame as PPM at exit
  --tohost          stop when the ELF's `tohost` symbol is written (riscv-tests convention)
  --uart-stdio      connect the UART to the terminal (default)
  --fast            do not slow down to real time
  --stats           print instruction count and speed at exit
  --env NAME=VALUE  environment of the program of --user (empty by default)

Exit status: 0 = halted OK; the guest's code (1-255) = halted with failure; 2 = usage or file
error; 124 = --max-instr reached; 125 = guest idle forever. In user mode, the program's status or
128 + signal. On a terminal, Ctrl-A x quits.

Event script, one event per line, `#` comments. TIME is an mtime value, or +N after the last one:
  TIME down|up USAGE     key, USB HID usage number      TIME move DX DY
  TIME button N 0|1      0 left, 1 right, 2 middle      TIME wheel DELTA
  TIME text STRING       UART input to end of line; \\n \\r \\t \\\\ \\xHH escapes
  TIME input WORD        raw event word";

fn die(msg: impl std::fmt::Display) -> ! {
    eprintln!("n2d-emu: {msg}");
    exit(2)
}

fn read_file(path: &str) -> Vec<u8> {
    std::fs::read(path).unwrap_or_else(|e| die(format!("{path}: {e}")))
}

fn number(s: &str) -> Option<u64> {
    match s.strip_prefix("0x") {
        Some(h) => u64::from_str_radix(h, 16).ok(),
        None => s.parse().ok(),
    }
}

#[derive(Default)]
struct Options {
    rom: Option<String>,
    kernel: Option<String>,
    load: Vec<(u32, String)>,
    disk: Option<String>,
    snapshot: bool,
    ram_mb: Option<u32>,
    timebase: u32,
    max_instr: Option<u64>,
    trace: Option<String>,
    deterministic: bool,
    net: bool,
    access: HostAccess,
    events: Option<String>,
    screenshot: Option<String>,
    tohost: bool,
    fast: bool,
    stats: bool,
    env: Vec<Vec<u8>>,
}

fn main() {
    let mut o = Options::default();
    let mut args = std::env::args_os().skip(1);
    while let Some(arg) = args.next() {
        let arg = arg.into_string().unwrap_or_else(|a| die(format!("bad argument {a:?}")));
        if arg == "--user" {
            return user_mode(&o, args.collect());
        }
        let mut text = || {
            let v = args.next().unwrap_or_else(|| die(format!("{arg} needs a value")));
            v.into_string().unwrap_or_else(|v| die(format!("bad argument {v:?}")))
        };
        let num = |s: String| number(&s).unwrap_or_else(|| die(format!("bad number {s}")));
        let small = |s: String| u32::try_from(num(s)).unwrap_or_else(|_| die("number too large"));
        match arg.as_str() {
            "--rom" => o.rom = Some(text()),
            "--kernel" => o.kernel = Some(text()),
            "--load" => {
                let v = text();
                let (addr, file) = v.split_once(':').unwrap_or_else(|| die("--load needs ADDR:FILE"));
                o.load.push((small(addr.to_string()), file.to_string()));
            }
            "--disk" => o.disk = Some(text()),
            "--snapshot" => o.snapshot = true,
            "--ram" => o.ram_mb = Some(small(text())),
            "--timebase" => o.timebase = small(text()),
            "--max-instr" => o.max_instr = Some(num(text())),
            "--trace" => o.trace = Some(text()),
            "--deterministic" => o.deterministic = true,
            "--net" => o.net = true,
            "--net-host" => {
                o.net = true;
                for p in text().split(',') {
                    match number(p).and_then(|n| u16::try_from(n).ok()) {
                        Some(n @ 1..) => o.access.ports.push(n),
                        _ => die(format!("--net-host: bad port `{p}`")),
                    }
                }
            }
            "--net-lan" => (o.net, o.access.lan) = (true, true),
            "--events" => o.events = Some(text()),
            "--screenshot" => o.screenshot = Some(text()),
            "--tohost" => o.tohost = true,
            "--uart-stdio" => {}
            "--fast" => o.fast = true,
            "--stats" => o.stats = true,
            "--env" => o.env.push(text().into_bytes()),
            "--help" | "-h" => {
                println!("{USAGE}");
                return;
            }
            _ => die(format!("unknown option {arg} (see --help)")),
        }
    }
    if o.rom.is_none() && o.kernel.is_none() && o.load.is_empty() {
        die("nothing to run: give --kernel, --rom or --load (see --help)");
    }
    let code = Session::new(o).run();
    exit(code)
}

fn megabytes(mb: u32) -> u32 {
    if !(1..=2047).contains(&mb) {
        die("--ram must be between 1 and 2047");
    }
    mb << 20
}

#[cfg(unix)]
fn user_mode(o: &Options, args: Vec<std::ffi::OsString>) {
    use n2d_emu::user::{run, Exit};
    use std::os::unix::ffi::OsStringExt;
    let args: Vec<Vec<u8>> = args.into_iter().map(|a| a.into_vec()).collect();
    let Some(prog) = args.first() else { die("--user needs a program") };
    let name = String::from_utf8_lossy(prog).into_owned();
    let image = std::fs::read(std::ffi::OsString::from_vec(prog.clone()))
        .unwrap_or_else(|e| die(format!("{name}: {e}")));
    let start = Instant::now();
    let ram = megabytes(o.ram_mb.unwrap_or(256));
    let limit = o.max_instr.unwrap_or(u64::MAX);
    let (end, retired) = run(&image, &args, &o.env, ram, limit).unwrap_or_else(|e| die(format!("{name}: {e}")));
    if o.stats {
        print_stats(retired, start.elapsed());
    }
    exit(match end {
        Exit::Code(c) => c,
        Exit::Killed(signal, what) => {
            eprintln!("n2d-emu: {name}: {what}");
            128 + signal
        }
        Exit::Limit => {
            eprintln!("n2d-emu: {name}: instruction limit reached");
            124
        }
    })
}

#[cfg(not(unix))]
fn user_mode(_: &Options, _: Vec<std::ffi::OsString>) {
    die("user mode needs a Unix host")
}

fn print_stats(retired: u64, t: Duration) {
    let s = t.as_secs_f64();
    eprintln!("n2d-emu: {retired} instructions in {s:.3} s, {:.1} MIPS", retired as f64 / s / 1e6);
}

struct Session {
    o: Options,
    m: Machine,
    disk: Option<File>,
    trace: Option<BufWriter<File>>,
    tohost: Option<u32>,
    stdin: Option<Receiver<u8>>,
    /// Byte received while waiting in `idle`.
    held: Option<u8>,
    escape: bool,
    quit: bool,
}

impl Session {
    fn new(o: Options) -> Session {
        let config = Config {
            ram_bytes: megabytes(o.ram_mb.unwrap_or(128)),
            timebase_hz: o.timebase,
            deterministic: o.deterministic,
        };
        let mut m = Machine::new(config).unwrap_or_else(|| die("out of memory"));
        if o.net {
            if o.deterministic && (o.access.lan || !o.access.ports.is_empty()) {
                die("--net-host and --net-lan cannot be used with --deterministic");
            }
            m.plug_gateway(o.access.clone());
        }
        let mut tohost = None;
        if let Some(p) = &o.rom {
            m.load_rom(&read_file(p)).unwrap_or_else(|e| die(format!("{p}: {e}")));
        }
        if let Some(p) = &o.kernel {
            let image = read_file(p);
            m.load_elf(&image).unwrap_or_else(|e| die(format!("{p}: {e}")));
            if o.tohost {
                tohost = Elf::parse(&image).ok().and_then(|e| e.symbol("tohost"));
                if tohost.is_none() {
                    die(format!("{p}: no `tohost` symbol"));
                }
            }
        }
        for (addr, p) in &o.load {
            m.load(*addr, &read_file(p)).unwrap_or_else(|e| die(format!("{p}: {e}")));
        }
        let mut disk = None;
        if let Some(p) = &o.disk {
            let image = read_file(p);
            if image.len() % N2D_SECTOR_SIZE as usize != 0 {
                die(format!("{p}: size is not a multiple of 512"));
            }
            m.blk.attach(image);
            if !o.snapshot {
                let f = OpenOptions::new().write(true).open(p);
                disk = Some(f.unwrap_or_else(|e| die(format!("{p}: {e} (use --snapshot for a read-only image)"))));
            }
        }
        if let Some(p) = &o.events {
            let script = String::from_utf8(read_file(p)).unwrap_or_else(|_| die(format!("{p}: not UTF-8")));
            for (t, kind, value) in parse_events(&script).unwrap_or_else(|e| die(format!("{p}:{e}"))) {
                m.event_at(t, kind, value);
            }
        }
        let trace = o.trace.as_ref().map(|p| {
            m.set_trace(true);
            BufWriter::with_capacity(1 << 20, File::create(p).unwrap_or_else(|e| die(format!("{p}: {e}"))))
        });
        let stdin = (!o.deterministic).then(spawn_stdin);
        Session { o, m, disk, trace, tohost, stdin, held: None, escape: false, quit: false }
    }

    fn set_clock(&mut self) {
        let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH);
        self.m.set_rtc(now.map_or(0, |d| d.as_secs()));
    }

    fn run(mut self) -> i32 {
        let tty = !self.o.deterministic && std::io::stdin().is_terminal();
        let _raw = tty.then(RawTerminal::enter);
        self.set_clock();
        let start = Instant::now();
        // Wall time and mtime at the last point where both were in step.
        let mut anchor = (start, 0u64);
        let timebase = self.m.timebase() as u64;
        // Tracing keeps slices short so that the record buffer never fills up.
        let (mut used, mut retired) = (0u64, 0u64);
        let mut was_fast = self.o.fast;
        let code = loop {
            self.feed_uart();
            self.m.poll_gateway();
            // The guest's timers must not run ahead of a host it is waiting for.
            let fast = self.o.fast && !self.host_busy();
            if was_fast && !fast {
                anchor = (Instant::now(), self.m.mtime());
            }
            was_fast = fast;
            let slice = if self.trace.is_some() { 1 << 16 } else if fast { 1 << 20 } else { timebase / 250 };
            let left = self.o.max_instr.map_or(u64::MAX, |n| n - used);
            if left == 0 {
                eprintln!("n2d-emu: --max-instr reached, pc {:#010x}, mode {}", self.m.pc(), self.m.prv());
                break 124;
            }
            let budget = slice.max(1).min(left);
            let before = self.m.mtime();
            let status = self.m.run(budget as u32);
            used += if status == Status::Budget { budget } else { self.m.mtime() - before };
            self.flush_output();
            if let Some(code) = self.check_tohost() {
                break code;
            }
            if self.quit {
                break 0;
            }
            match status {
                Status::Budget => {}
                Status::HaltOk => break 0,
                Status::HaltFail => match self.m.exit_code() & 0xff {
                    0 => break 1,
                    c => break c as i32,
                },
                Status::Reset => {
                    retired += self.m.retired();
                    self.m.reset();
                    self.set_clock();
                    anchor = (Instant::now(), 0);
                    continue;
                }
                Status::Idle => {
                    // Only the terminal or the host's network can wake the guest now.
                    if !self.wait_input() {
                        eprintln!("n2d-emu: guest idle forever, pc {:#010x}", self.m.pc());
                        break 125;
                    }
                    if !fast {
                        let ticks = anchor.0.elapsed().as_secs_f64() * timebase as f64;
                        let lag = (anchor.1 + ticks as u64).saturating_sub(self.m.mtime());
                        self.m.advance(lag.min(u32::MAX as u64) as u32);
                    }
                }
            }
            if !fast {
                let ahead = Duration::from_secs_f64((self.m.mtime() - anchor.1) as f64 / timebase as f64);
                let real = anchor.0.elapsed();
                if ahead > real {
                    std::thread::sleep(ahead - real);
                } else if real - ahead > Duration::from_millis(100) {
                    anchor = (Instant::now(), self.m.mtime()); // too slow: do not try to catch up
                }
            }
        };
        self.write_disk();
        if self.o.stats {
            print_stats(retired + self.m.retired(), start.elapsed());
        }
        if let Some(p) = &self.o.screenshot {
            write_ppm(p, &self.m).unwrap_or_else(|e| die(format!("{p}: {e}")));
        }
        code
    }

    /// Hand typed bytes to the guest, no more than its receive queue can take.
    fn feed_uart(&mut self) {
        let Some(rx) = &self.stdin else { return };
        let mut closed = false;
        for _ in 0..self.m.uart.rx_space() {
            let byte = match self.held.take() {
                Some(b) => b,
                None => match rx.try_recv() {
                    Ok(b) => b,
                    Err(TryRecvError::Empty) => break,
                    Err(TryRecvError::Disconnected) => {
                        closed = true;
                        break;
                    }
                },
            };
            if self.escape {
                self.escape = false;
                if byte == b'x' {
                    self.quit = true;
                    return;
                }
            } else if byte == 1 && std::io::stdin().is_terminal() {
                self.escape = true;
                continue;
            }
            self.m.event_now(EVENT_UART, byte as u32);
        }
        if closed {
            self.stdin = None;
        }
    }

    /// Is the guest talking to the host's network?
    fn host_busy(&self) -> bool {
        self.m.gateway.as_ref().is_some_and(|g| g.host_busy())
    }

    /// Wait a little for input; false if none can ever come.
    fn wait_input(&mut self) -> bool {
        if self.held.is_some() {
            return true;
        }
        let busy = self.host_busy();
        let wait = Duration::from_millis(if busy { 1 } else { 5 });
        let Some(rx) = &self.stdin else {
            std::thread::sleep(wait);
            return busy;
        };
        match rx.recv_timeout(wait) {
            Ok(b) => self.held = Some(b),
            Err(RecvTimeoutError::Timeout) => {}
            Err(RecvTimeoutError::Disconnected) => self.stdin = None,
        }
        self.held.is_some() || self.stdin.is_some() || busy
    }

    fn flush_output(&mut self) {
        if !self.m.uart.tx.is_empty() {
            let bytes: Vec<u8> = self.m.uart.tx.drain(..).collect();
            let mut out = std::io::stdout().lock();
            if out.write_all(&bytes).and_then(|_| out.flush()).is_err() {
                self.quit = true; // nobody is reading
            }
        }
        if let Some(t) = &mut self.trace {
            for r in self.m.take_trace(usize::MAX) {
                writeln!(t, "{r}").unwrap_or_else(|e| die(format!("trace: {e}")));
            }
        }
        if self.m.gateway.is_none() {
            self.m.net.tx_queue.clear(); // nobody is listening
        }
        if self.m.blk.flush_seq != 0 && std::mem::take(&mut self.m.blk.flush_seq) != 0 {
            self.write_disk();
        }
    }

    /// Copy sectors the guest has written back to the image file.
    fn write_disk(&mut self) {
        let Some(f) = &mut self.disk else { return };
        const N: usize = N2D_SECTOR_SIZE as usize;
        for s in self.m.blk.take_dirty(usize::MAX) {
            let at = s as usize * N;
            f.seek(SeekFrom::Start(at as u64))
                .and_then(|_| f.write_all(&self.m.blk.image[at..at + N]))
                .unwrap_or_else(|e| die(format!("disk image: {e}")));
        }
    }

    /// riscv-tests: an odd value in `tohost` ends the run, code = value >> 1.
    fn check_tohost(&self) -> Option<i32> {
        let b = self.m.peek(self.tohost?, 4)?;
        match u32::from_le_bytes(b.try_into().unwrap()) {
            0 => None,
            v if v & 1 == 0 => {
                eprintln!("n2d-emu: unsupported tohost request {v:#x}");
                Some(255)
            }
            1 => Some(0),
            v => {
                eprintln!("n2d-emu: test case {} failed (tohost {v:#x})", v >> 1);
                Some((v >> 1).min(255) as i32)
            }
        }
    }
}

fn spawn_stdin() -> Receiver<u8> {
    let (tx, rx) = channel();
    std::thread::spawn(move || {
        let mut buf = [0; 4096];
        let mut stdin = std::io::stdin().lock();
        while let Ok(n @ 1..) = stdin.read(&mut buf) {
            if buf[..n].iter().any(|&b| tx.send(b).is_err()) {
                break;
            }
        }
    });
    rx
}

/// Puts the terminal in raw mode through stty(1); restores it when dropped.
struct RawTerminal(Option<String>);

impl RawTerminal {
    fn enter() -> Self {
        let stty = |args: &[&str]| Command::new("stty").args(args).stdin(Stdio::inherit()).output().ok();
        let saved = stty(&["-g"]).filter(|o| o.status.success());
        stty(&["raw", "-echo", "opost", "onlcr"]);
        RawTerminal(saved.and_then(|o| String::from_utf8(o.stdout).ok()).map(|s| s.trim().to_string()))
    }
}

impl Drop for RawTerminal {
    fn drop(&mut self) {
        if let Some(s) = &self.0 {
            let _ = Command::new("stty").arg(s).stdin(Stdio::inherit()).status();
        }
    }
}

fn write_ppm(path: &str, m: &Machine) -> std::io::Result<()> {
    let (pixels, w, h) = m.frame();
    let mut out = format!("P6\n{w} {h}\n255\n").into_bytes();
    out.extend(pixels.chunks_exact(4).flat_map(|p| [p[2], p[1], p[0]]));
    std::fs::write(path, out)
}

/// Parse an event script to (mtime, kind, value); the error starts with the line number.
fn parse_events(script: &str) -> Result<Vec<(u64, u32, u32)>, String> {
    let mut out = Vec::new();
    let mut now = 0u64;
    for (i, line) in script.lines().enumerate() {
        let line = line.trim_start();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let bad = || format!("{}: cannot parse `{line}`", i + 1);
        let (time, rest) = line.split_once(' ').ok_or_else(bad)?;
        now = match time.strip_prefix('+') {
            Some(d) => now + number(d).ok_or_else(bad)?,
            None => number(time).ok_or_else(bad)?,
        };
        let (verb, rest) = rest.trim_start().split_once(' ').ok_or_else(bad)?;
        if verb == "text" {
            let bytes = unescape(rest).ok_or_else(bad)?;
            out.extend(bytes.into_iter().map(|b| (now, EVENT_UART, b as u32)));
            continue;
        }
        let args: Vec<i64> = rest
            .split_whitespace()
            .map(|w| match w.strip_prefix('-') {
                Some(w) => number(w).map(|v| -(v as i64)),
                None => number(w).map(|v| v as i64),
            })
            .collect::<Option<_>>()
            .ok_or_else(bad)?;
        let word = |ty: u32, low: i64| ty << 24 | low as u32 & 0xff_ffff;
        let value = match (verb, args.as_slice()) {
            ("down", [k]) => word(N2D_EV_KEY_DOWN, *k),
            ("up", [k]) => word(N2D_EV_KEY_UP, *k),
            ("move", [dx, dy]) => word(N2D_EV_MOUSE_MOVE, (dx & 0xfff) << 12 | dy & 0xfff),
            ("button", [b, on]) => word(N2D_EV_MOUSE_BTN, (*on != 0) as i64 * 0x100 | b & 0xff),
            ("wheel", [d]) => word(N2D_EV_MOUSE_WHEEL, d & 0xff),
            ("input", [w]) => *w as u32,
            _ => return Err(bad()),
        };
        out.push((now, EVENT_INPUT, value));
    }
    Ok(out)
}

fn unescape(s: &str) -> Option<Vec<u8>> {
    let mut out = Vec::new();
    let mut it = s.bytes();
    while let Some(b) = it.next() {
        if b != b'\\' {
            out.push(b);
            continue;
        }
        out.push(match it.next()? {
            b'n' => b'\n',
            b'r' => b'\r',
            b't' => b'\t',
            b'\\' => b'\\',
            b'x' => {
                let hex = [it.next()?, it.next()?];
                u8::from_str_radix(std::str::from_utf8(&hex).ok()?, 16).ok()?
            }
            _ => return None,
        });
    }
    Some(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn event_scripts() {
        let e = parse_events("# c\n100 down 0x04\n+5 up 4\n+0 move -1 2\n\n0x200 text a\\n\\x41 b\n600 button 1 1\n600 wheel -1\n");
        assert_eq!(
            e.unwrap(),
            [
                (100, 0, 0x0100_0004), (105, 0, 0x0200_0004), (105, 0, 0x03ff_f002),
                (512, 1, 97), (512, 1, 10), (512, 1, 65), (512, 1, 32), (512, 1, 98),
                (600, 0, 0x0400_0101), (600, 0, 0x0500_00ff),
            ]
        );
        assert!(parse_events("1 down").is_err());
        assert!(parse_events("1 jump 3").unwrap_err().starts_with("1:"));
    }
}
