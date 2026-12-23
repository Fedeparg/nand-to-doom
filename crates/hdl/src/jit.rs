//! Optional back end of the fast simulator: translates tape blocks to x86-64 machine code.
//!
//! One function per block, called with `rdi` = value slots and `rsi` = flag words. Every instruction computes its
//! result in `rax`; results that later instructions of the block need are kept in registers while there are
//! any, else in their scratch slots. Results used outside the block are compared with the previous value and,
//! if different, stored and announced by setting flag bits, all inline.
//!
//! On other targets, or if the system refuses executable memory, `Code::new` returns None and the
//! interpreter in `fast` does the same work.

use crate::fast::{Ins, Tape, K};
use crate::sim::SparseMem;

type Entry = unsafe extern "sysv64" fn(*mut u64, *mut u64);

pub(crate) struct Code {
    base: *mut u8,
    len: usize,
    entries: Vec<Entry>,
}

// SAFETY: the mapping is owned, and immutable once built.
unsafe impl Send for Code {}

#[cfg(all(target_arch = "x86_64", target_os = "linux"))]
mod sys {
    extern "C" {
        fn mmap(addr: *mut u8, len: usize, prot: i32, flags: i32, fd: i32, off: i64) -> *mut u8;
        fn mprotect(addr: *mut u8, len: usize, prot: i32) -> i32;
        fn munmap(addr: *mut u8, len: usize) -> i32;
    }
    const READ: i32 = 1;
    const WRITE: i32 = 2;
    const EXEC: i32 = 4;
    const PRIVATE_ANONYMOUS: i32 = 0x22;

    /// Copies code to fresh executable memory.
    pub fn map(code: &[u8]) -> Option<*mut u8> {
        // SAFETY: a new private mapping, written within its length before it becomes read-only and executable.
        unsafe {
            let p = mmap(std::ptr::null_mut(), code.len(), READ | WRITE, PRIVATE_ANONYMOUS, -1, 0);
            if p.is_null() || p as isize == -1 {
                return None;
            }
            std::ptr::copy_nonoverlapping(code.as_ptr(), p, code.len());
            if mprotect(p, code.len(), READ | EXEC) != 0 {
                munmap(p, code.len());
                return None;
            }
            Some(p)
        }
    }
    /// # Safety
    /// `p` must come from `map` with this length, and nothing may run or read it any more.
    pub unsafe fn unmap(p: *mut u8, len: usize) {
        munmap(p, len);
    }
}

#[cfg(not(all(target_arch = "x86_64", target_os = "linux")))]
mod sys {
    pub fn map(_: &[u8]) -> Option<*mut u8> {
        None
    }
    pub unsafe fn unmap(_: *mut u8, _: usize) {}
}

impl Drop for Code {
    fn drop(&mut self) {
        // SAFETY: `base` and `len` describe our mapping, and `entries` dies with it.
        unsafe { sys::unmap(self.base, self.len) }
    }
}

/// Called by generated code for memory reads.
unsafe extern "sysv64" fn mem_read(mem: *const SparseMem, addr: u64, limb: u64) -> u64 {
    (*mem).read_limb(addr, limb as usize)
}

const RAX: u8 = 0;
const RCX: u8 = 1;
const RDX: u8 = 2;
const RBX: u8 = 3;
const RBP: u8 = 5;
const RSI: u8 = 6;
const RDI: u8 = 7;
/// Registers for values; the first ones survive calls and must be saved on entry, the rest around calls.
const POOL: [u8; 10] = [RBX, RBP, 12, 13, 14, 15, 8, 9, 10, 11];
const SAVED: usize = 6;

#[derive(Clone, Copy, PartialEq, Debug)]
enum Loc {
    Reg(u8),
    Slot(u32),
}

// Opcodes of the form `op reg, r/m`.
const MOV: u8 = 0x8B;
const ADD: u8 = 0x03;
const OR: u8 = 0x0B;
const AND: u8 = 0x23;
const SUB: u8 = 0x2B;
const XOR: u8 = 0x33;
const CMP: u8 = 0x3B;
// Condition codes.
const B: u8 = 2;
const AE: u8 = 3;
const E: u8 = 4;
const A: u8 = 7;
const NP: u8 = 11;
const L: u8 = 12;
// Shift operations.
const SHL: u8 = 4;
const SHR: u8 = 5;
const SAR: u8 = 7;

struct Asm {
    b: Vec<u8>,
}

impl Asm {
    fn imm32(&mut self, x: u32) {
        self.b.extend(x.to_le_bytes());
    }
    /// REX prefix (64-bit if `wide`), opcode bytes, ModRM with `reg` and a register or `[rdi + slot * 8]`.
    fn op(&mut self, wide: bool, opcode: &[u8], reg: u8, rm: Loc) {
        let rm_hi = matches!(rm, Loc::Reg(r) if r > 7) as u8;
        self.b.push(0x40 | (wide as u8) << 3 | (reg >> 3) << 2 | rm_hi);
        self.b.extend(opcode);
        match rm {
            Loc::Reg(r) => self.b.push(0xC0 | (reg & 7) << 3 | r & 7),
            Loc::Slot(s) => {
                self.b.push(0x80 | (reg & 7) << 3 | RDI);
                self.imm32(s * 8);
            }
        }
    }
    fn alu(&mut self, opcode: u8, reg: u8, rm: Loc) {
        self.op(true, &[opcode], reg, rm);
    }
    fn load(&mut self, reg: u8, from: Loc) {
        if from != Loc::Reg(reg) {
            self.alu(MOV, reg, from);
        }
    }
    fn store(&mut self, slot: u32, reg: u8) {
        self.op(true, &[0x89], reg, Loc::Slot(slot));
    }
    fn const32(&mut self, reg: u8, x: u32) {
        self.op(false, &[0xC7], 0, Loc::Reg(reg));
        self.imm32(x);
    }
    fn const64(&mut self, reg: u8, x: u64) {
        self.b.extend([0x48 | reg >> 3, 0xB8 | reg & 7]);
        self.b.extend(x.to_le_bytes());
    }
    fn shift(&mut self, op: u8, reg: u8, n: u32) {
        if n != 0 {
            self.op(true, &[0xC1], op, Loc::Reg(reg));
            self.b.push(n as u8);
        }
    }
    fn shift_cl(&mut self, op: u8, reg: u8) {
        self.op(true, &[0xD3], op, Loc::Reg(reg));
    }
    /// Keeps the low `w` bits.
    fn mask(&mut self, reg: u8, w: u8) {
        match w {
            64.. => {}
            33..=63 => {
                self.shift(SHL, reg, 64 - w as u32);
                self.shift(SHR, reg, 64 - w as u32);
            }
            32 => self.op(false, &[MOV], reg, Loc::Reg(reg)),
            _ => {
                self.op(false, &[0x81], 4, Loc::Reg(reg));
                self.imm32((1u32 << w) - 1);
            }
        }
    }
    /// `rax = condition`, from the flags.
    fn set(&mut self, cc: u8) {
        self.op(false, &[0x0F, 0x90 | cc], 0, Loc::Reg(RAX));
        self.op(false, &[0x0F, 0xB6], RAX, Loc::Reg(RAX));
    }
    fn cmov(&mut self, cc: u8, reg: u8, from: Loc) {
        self.op(true, &[0x0F, 0x40 | cc], reg, from);
    }
    /// Forward jump; `land` fills in the distance.
    fn jump(&mut self, cc: Option<u8>) -> usize {
        match cc {
            Some(cc) => self.b.extend([0x0F, 0x80 | cc]),
            None => self.b.push(0xE9),
        }
        self.imm32(0);
        self.b.len()
    }
    fn land(&mut self, from: usize) {
        let d = (self.b.len() - from) as u32;
        self.b[from - 4..from].copy_from_slice(&d.to_le_bytes());
    }
    fn push(&mut self, r: u8) {
        self.b.extend([0x40 | r >> 3, 0x50 | r & 7]);
    }
    fn pop(&mut self, r: u8) {
        self.b.extend([0x40 | r >> 3, 0x58 | r & 7]);
    }
    /// `rax = rdi[rax + slot]`
    fn load_indexed(&mut self, slot: u32) {
        self.b.extend([0x48, 0x8B, 0x84, 0xC7]);
        self.imm32(slot * 8);
    }
    /// `flags |= bits`, on the 32-bit word at index `word` from rsi.
    fn set_flags(&mut self, word: u32, bits: u32) {
        self.b.extend([0x81, 0x80 | 1 << 3 | RSI]);
        self.imm32(word * 4);
        self.imm32(bits);
    }

    /// Computes one instruction into rax. `busy` are the pool registers that must survive a call.
    fn ins(&mut self, i: &Ins, a: Loc, b: Loc, c: Loc, tables: &[u32], mems: *const SparseMem, busy: &[u8]) {
        let (p, q) = (i.p as u32, i.q);
        let simple = |s: &mut Asm, op: u8| {
            s.load(RAX, a);
            s.alu(op, RAX, b);
        };
        // The field `p..p+q` of `from`.
        let field = |s: &mut Asm, reg: u8, from: Loc| {
            s.load(reg, from);
            s.shift(SHR, reg, p);
            if p + (q as u32) < 64 {
                s.mask(reg, q);
            }
        };
        match i.k {
            K::And => simple(self, AND),
            K::Or => simple(self, OR),
            K::Xor => simple(self, XOR),
            K::Not => {
                self.load(RAX, a);
                self.op(true, &[0xF7], 2, Loc::Reg(RAX));
                self.mask(RAX, q);
            }
            K::AndNot | K::OrNot => {
                self.load(RAX, b);
                self.op(true, &[0xF7], 2, Loc::Reg(RAX));
                if i.k == K::OrNot {
                    self.mask(RAX, q);
                }
                self.alu(if i.k == K::OrNot { OR } else { AND }, RAX, a);
            }
            K::Add | K::Sub => {
                simple(self, if i.k == K::Add { ADD } else { SUB });
                self.mask(RAX, q);
            }
            K::Mul => {
                self.load(RAX, a);
                self.op(true, &[0x0F, 0xAF], RAX, b);
                self.mask(RAX, q);
            }
            K::MulHi => {
                self.load(RAX, a);
                self.op(true, &[0xF7], 4, b);
                self.load(RAX, Loc::Reg(RDX));
            }
            K::SMul => {
                self.load(RAX, a);
                self.op(true, &[0xF7], 5, b);
                if i.c == 64 {
                    self.load(RAX, Loc::Reg(RDX));
                }
                self.mask(RAX, q);
            }
            K::Eq | K::Ult => {
                simple(self, CMP);
                self.set(if i.k == K::Eq { E } else { B });
            }
            K::EqImm => {
                field(self, RAX, a);
                self.const32(RCX, i.c);
                self.alu(CMP, RAX, Loc::Reg(RCX));
                self.set(E);
            }
            K::Slt => {
                self.load(RAX, a);
                self.load(RCX, b);
                self.shift(SHL, RAX, p);
                self.shift(SHL, RCX, p);
                self.alu(CMP, RAX, Loc::Reg(RCX));
                self.set(L);
            }
            K::Shl | K::Shr => {
                self.load(RAX, a);
                self.load(RCX, b);
                self.shift_cl(if i.k == K::Shl { SHL } else { SHR }, RAX);
                self.mask(RAX, q);
                self.const32(RDX, 0);
                self.op(true, &[0x83], 7, Loc::Reg(RCX));
                self.b.push(64);
                self.cmov(AE, RAX, Loc::Reg(RDX));
            }
            K::Sra => {
                self.load(RAX, a);
                self.load(RCX, b);
                self.const32(RDX, 63);
                self.alu(CMP, RCX, Loc::Reg(RDX));
                self.cmov(A, RCX, Loc::Reg(RDX));
                self.shift(SHL, RAX, p);
                self.shift(SAR, RAX, p);
                self.shift_cl(SAR, RAX);
                self.mask(RAX, q);
            }
            K::Mux => {
                self.load(RAX, b);
                self.op(true, &[0x83], 7, a);
                self.b.push(0);
                self.cmov(E, RAX, c);
            }
            K::Ext => field(self, RAX, a),
            K::Put => {
                field(self, RAX, a);
                self.shift(SHL, RAX, i.r as u32);
            }
            K::Ins => {
                field(self, RAX, b);
                self.shift(SHL, RAX, i.r as u32);
                self.alu(OR, RAX, a);
            }
            K::Sext => {
                self.load(RAX, a);
                self.shift(SHL, RAX, 64 - p);
                self.shift(SAR, RAX, 64 - p);
                self.mask(RAX, q);
            }
            K::Parity => {
                self.load(RAX, a);
                for n in [32, 16, 8] {
                    self.load(RCX, Loc::Reg(RAX));
                    self.shift(SHR, RCX, n);
                    self.alu(XOR, RAX, Loc::Reg(RCX));
                }
                // The parity flag covers the low byte and means "even".
                self.b.extend([0x84, 0xC0]);
                self.set(NP);
            }
            K::Sel | K::SelSeq => {
                self.load(RAX, a);
                self.const32(RCX, i.c);
                self.alu(CMP, RAX, Loc::Reg(RCX));
                let out = self.jump(Some(AE));
                if i.k == K::Sel {
                    self.const64(RCX, tables[i.b as usize..].as_ptr() as u64);
                    // mov eax, [rcx + rax * 4]
                    self.b.extend([0x8B, 0x04, 0x81]);
                }
                self.load_indexed(if i.k == K::Sel { 0 } else { i.b });
                let end = self.jump(None);
                self.land(out);
                self.const32(RAX, 0);
                self.land(end);
            }
            K::Mem => {
                let live: Vec<u8> = busy.iter().copied().filter(|r| (8..12).contains(r)).chain([RDI, RSI]).collect();
                live.iter().for_each(|&r| self.push(r));
                // On entry rsp is 8 below a multiple of 16; six registers were pushed.
                let pad = live.len() % 2 == 0;
                if pad {
                    self.push(RAX);
                }
                self.load(RAX, a);
                self.const32(RDX, p);
                self.load(RSI, Loc::Reg(RAX));
                self.const64(RDI, mems.wrapping_add(i.b as usize) as u64);
                let f: unsafe extern "sysv64" fn(*const SparseMem, u64, u64) -> u64 = mem_read;
                self.const64(RAX, f as usize as u64);
                self.b.extend([0xFF, 0xD0]);
                if pad {
                    self.pop(RCX);
                }
                live.iter().rev().for_each(|&r| self.pop(r));
            }
        }
    }

    /// Publishes rax in a shared slot and wakes its users if it changed.
    fn export(&mut self, slot: u32, wakes: &[u32]) {
        if wakes.is_empty() {
            return self.store(slot, RAX);
        }
        self.alu(CMP, RAX, Loc::Slot(slot));
        let same = self.jump(Some(E));
        self.store(slot, RAX);
        let mut words: Vec<(u32, u32)> = vec![];
        for &w in wakes {
            match words.iter_mut().find(|x| x.0 == w / 32) {
                Some(x) => x.1 |= 1 << (w % 32),
                None => words.push((w / 32, 1 << (w % 32))),
            }
        }
        words.into_iter().for_each(|(w, b)| self.set_flags(w, b));
        self.land(same);
    }

    fn block(&mut self, t: &Tape, k: usize, mems: *const SparseMem) {
        let bl = t.blocks[k];
        let ins = &t.ins[bl.i0 as usize..bl.i1 as usize];
        let n = ins.len();
        let own = |s: u32| (s >= t.scratch).then(|| (s - t.scratch) as usize);
        let mut last = vec![None; n];
        // Table entries are fetched by address, so they must be in memory.
        let mut in_memory = vec![false; n];
        for (j, i) in ins.iter().enumerate() {
            i.args(&t.tables, |s| {
                if let Some(x) = own(s) {
                    last[x] = Some(j);
                }
            });
            if i.k == K::Sel {
                t.tables[i.b as usize..(i.b + i.c) as usize].iter().filter_map(|&s| own(s)).for_each(|x| in_memory[x] = true);
            }
        }
        let mut exports: Vec<Vec<usize>> = vec![vec![]; n];
        for e in bl.e0 as usize..bl.e1 as usize {
            exports[(t.exports[e].from - t.scratch) as usize].push(e);
        }
        POOL[..SAVED].iter().for_each(|&r| self.push(r));
        let mut free: Vec<u8> = POOL.iter().rev().copied().collect();
        let mut loc: Vec<Loc> = (0..n).map(|j| Loc::Slot(t.scratch + j as u32)).collect();
        for (j, i) in ins.iter().enumerate() {
            let at = |s: u32| own(s).map_or(Loc::Slot(s), |x| loc[x]);
            let (a, b, c) = match i.k {
                K::Mux => (at(i.a), at(i.b), at(i.c)),
                K::Not | K::EqImm | K::Ext | K::Put | K::Sext | K::Parity | K::Mem | K::Sel | K::SelSeq => (at(i.a), Loc::Slot(0), Loc::Slot(0)),
                _ => (at(i.a), at(i.b), Loc::Slot(0)),
            };
            let busy: Vec<u8> = POOL.iter().copied().filter(|r| !free.contains(r)).collect();
            self.ins(i, a, b, c, &t.tables, mems, &busy);
            for x in 0..j {
                if let (Loc::Reg(r), true) = (loc[x], last[x] == Some(j)) {
                    free.push(r);
                    loc[x] = Loc::Slot(u32::MAX >> 4);
                }
            }
            for &e in &exports[j] {
                let e = &t.exports[e];
                self.export(e.to, &t.wakes[e.wake.a as usize..e.wake.c as usize]);
            }
            if last[j].is_none() {
                continue;
            }
            if in_memory[j] {
                self.store(t.scratch + j as u32, RAX);
            } else if let Some(r) = free.pop() {
                self.load(r, Loc::Reg(RAX));
                loc[j] = Loc::Reg(r);
            } else if let Some(&e) = exports[j].first() {
                loc[j] = Loc::Slot(t.exports[e].to);
            } else {
                self.store(t.scratch + j as u32, RAX);
            }
        }
        POOL[..SAVED].iter().rev().for_each(|&r| self.pop(r));
        self.b.push(0xC3);
    }
}

impl Code {
    /// Compiles all blocks. The code keeps the addresses of `t.tables` and `mems`: neither may be reallocated
    /// while the code lives.
    pub fn new(t: &Tape, mems: &[SparseMem]) -> Option<Code> {
        if !cfg!(all(target_arch = "x86_64", target_os = "linux")) || t.probe0 as usize * 8 > i32::MAX as usize {
            return None;
        }
        let mut asm = Asm { b: vec![] };
        let starts: Vec<usize> = (0..t.blocks.len())
            .map(|k| {
                let at = asm.b.len();
                asm.block(t, k, mems.as_ptr());
                at
            })
            .collect();
        if starts.is_empty() {
            return None;
        }
        let base = sys::map(&asm.b)?;
        // SAFETY: each start is the first byte of a complete function with this signature.
        let entries = starts.iter().map(|&s| unsafe { std::mem::transmute::<*mut u8, Entry>(base.add(s)) }).collect();
        Some(Code { base, len: asm.b.len(), entries })
    }

    /// # Safety
    /// `v` and `flags` must be the slots and flags the tape was compiled for, `k` a valid block, and the tables
    /// and memories given to `new` still in place.
    #[inline(always)]
    pub unsafe fn run(&self, k: usize, v: *mut u64, flags: *mut u64) {
        self.entries.get_unchecked(k)(v, flags)
    }

    pub fn size(&self) -> usize {
        self.len
    }
}
