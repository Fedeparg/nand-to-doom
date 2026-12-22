//! A few instruction encoders, enough to write bare-metal tests without a toolchain.
#![allow(dead_code)]
use n2d_defs::*;
use n2d_emu::{Config, Machine, Status};

pub const RAM: u32 = N2D_RAM_BASE;
/// `mtime` when the first instruction in RAM is about to run (the default ROM is two long).
pub const START: u64 = 2;

pub const ZERO: u32 = 0;
pub const RA: u32 = 1;
pub const T0: u32 = 5;
pub const T1: u32 = 6;
pub const T2: u32 = 7;
pub const S0: u32 = 8;
pub const S1: u32 = 9;
pub const A0: u32 = 10;
pub const A1: u32 = 11;
pub const A2: u32 = 12;
pub const A3: u32 = 13;

pub const ECALL: u32 = 0x73;
pub const EBREAK: u32 = 0x0010_0073;
pub const SRET: u32 = 0x1020_0073;
pub const MRET: u32 = 0x3020_0073;
pub const WFI: u32 = 0x1050_0073;
pub const SFENCE: u32 = 0x1200_0073;
pub const NOP: u32 = 0x13;

fn i(op: u32, f3: u32, rd: u32, rs1: u32, imm: i32) -> u32 {
    (imm as u32) << 20 | rs1 << 15 | f3 << 12 | rd << 7 | op
}
fn r(op: u32, f7: u32, f3: u32, rd: u32, rs1: u32, rs2: u32) -> u32 {
    f7 << 25 | rs2 << 20 | rs1 << 15 | f3 << 12 | rd << 7 | op
}
fn s(f3: u32, rs2: u32, off: i32, rs1: u32) -> u32 {
    let o = off as u32;
    (o >> 5 & 0x7f) << 25 | rs2 << 20 | rs1 << 15 | f3 << 12 | (o & 0x1f) << 7 | 0x23
}
fn b(f3: u32, rs1: u32, rs2: u32, off: i32) -> u32 {
    let o = off as u32;
    (o >> 12 & 1) << 31 | (o >> 5 & 0x3f) << 25 | rs2 << 20 | rs1 << 15 | f3 << 12 | (o >> 1 & 0xf) << 8 | (o >> 11 & 1) << 7 | 0x63
}
pub fn addi(rd: u32, rs1: u32, imm: i32) -> u32 { i(0x13, 0, rd, rs1, imm) }
pub fn lui(rd: u32, v: u32) -> u32 { v & 0xffff_f000 | rd << 7 | 0x37 }
pub fn add(rd: u32, a: u32, b: u32) -> u32 { r(0x33, 0, 0, rd, a, b) }
pub fn div(rd: u32, a: u32, b: u32) -> u32 { r(0x33, 1, 4, rd, a, b) }
pub fn rem(rd: u32, a: u32, b: u32) -> u32 { r(0x33, 1, 6, rd, a, b) }
pub fn mulhsu(rd: u32, a: u32, b: u32) -> u32 { r(0x33, 1, 2, rd, a, b) }
pub fn lw(rd: u32, off: i32, rs1: u32) -> u32 { i(3, 2, rd, rs1, off) }
pub fn lh(rd: u32, off: i32, rs1: u32) -> u32 { i(3, 1, rd, rs1, off) }
pub fn lbu(rd: u32, off: i32, rs1: u32) -> u32 { i(3, 4, rd, rs1, off) }
pub fn sw(rs2: u32, off: i32, rs1: u32) -> u32 { s(2, rs2, off, rs1) }
pub fn sb(rs2: u32, off: i32, rs1: u32) -> u32 { s(0, rs2, off, rs1) }
pub fn beq(a: u32, c: u32, off: i32) -> u32 { b(0, a, c, off) }
pub fn bne(a: u32, c: u32, off: i32) -> u32 { b(1, a, c, off) }
pub fn jal(rd: u32, off: i32) -> u32 {
    let o = off as u32;
    (o >> 20 & 1) << 31 | (o >> 1 & 0x3ff) << 21 | (o >> 11 & 1) << 20 | (o >> 12 & 0xff) << 12 | rd << 7 | 0x6f
}
pub fn jalr(rd: u32, rs1: u32, imm: i32) -> u32 { i(0x67, 0, rd, rs1, imm) }
pub fn csrrw(rd: u32, csr: u32, rs1: u32) -> u32 { i(0x73, 1, rd, rs1, csr as i32) }
pub fn csrrs(rd: u32, csr: u32, rs1: u32) -> u32 { i(0x73, 2, rd, rs1, csr as i32) }
pub fn csrrc(rd: u32, csr: u32, rs1: u32) -> u32 { i(0x73, 3, rd, rs1, csr as i32) }
pub fn csrrwi(rd: u32, csr: u32, v: u32) -> u32 { i(0x73, 5, rd, v, csr as i32) }
pub fn lr(rd: u32, rs1: u32) -> u32 { r(0x2f, 2 << 2, 2, rd, rs1, 0) }
pub fn sc(rd: u32, rs2: u32, rs1: u32) -> u32 { r(0x2f, 3 << 2, 2, rd, rs1, rs2) }
pub fn amoadd(rd: u32, rs2: u32, rs1: u32) -> u32 { r(0x2f, 0, 2, rd, rs1, rs2) }

/// Program builder.
#[derive(Default)]
pub struct Asm(pub Vec<u32>);

impl Asm {
    pub fn op(&mut self, insn: u32) -> &mut Self {
        self.0.push(insn);
        self
    }
    pub fn ops(&mut self, insns: &[u32]) -> &mut Self {
        self.0.extend_from_slice(insns);
        self
    }
    /// Always two instructions.
    pub fn li(&mut self, rd: u32, v: u32) -> &mut Self {
        let hi = v.wrapping_add(0x800) & 0xffff_f000;
        self.op(lui(rd, hi)).op(addi(rd, rd, v.wrapping_sub(hi) as i32))
    }
    /// Five instructions; clobbers t5, t6.
    pub fn poke(&mut self, addr: u32, v: u32) -> &mut Self {
        self.li(31, addr).li(30, v).op(sw(30, 0, 31))
    }
    /// Three instructions; clobbers t6.
    pub fn csr(&mut self, csr: u32, v: u32) -> &mut Self {
        self.li(31, v).op(csrrw(0, csr, 31))
    }
    pub fn nops(&mut self, n: usize) -> &mut Self {
        self.0.resize(self.0.len() + n, NOP);
        self
    }
    /// Halt OK; six instructions, the last loops.
    pub fn halt(&mut self) -> &mut Self {
        self.poke(N2D_TEST_BASE, N2D_TEST_PASS).op(jal(0, 0))
    }
    /// Pad with nops so that the next instruction is at RAM + `off`.
    pub fn at(&mut self, off: u32) -> &mut Self {
        assert!(self.0.len() <= off as usize / 4, "program ran past {off:#x}");
        self.0.resize(off as usize / 4, NOP);
        self
    }
    pub fn here(&self) -> u32 {
        RAM + self.0.len() as u32 * 4
    }
    pub fn bytes(&self) -> Vec<u8> {
        self.0.iter().flat_map(|w| w.to_le_bytes()).collect()
    }
}

pub fn asm() -> Asm {
    Asm::default()
}

pub fn machine_with(a: &Asm, timebase_hz: u32) -> Machine {
    let mut m = Machine::new(Config { ram_bytes: 4 << 20, timebase_hz, deterministic: true }).unwrap();
    m.load(RAM, &a.bytes()).unwrap();
    m
}
pub fn machine(a: &Asm) -> Machine {
    machine_with(a, 0)
}
/// Run a program that must halt by itself.
pub fn run(a: &Asm) -> Machine {
    let mut m = machine(a);
    assert_eq!(m.run(1_000_000), Status::HaltOk, "pc {:#x} mcause {:#x} mtval {:#x}", m.pc(), m.csr(0x342), m.csr(0x343));
    m
}

/// Minimal ELF32 executable: one RWX segment holding `a`, entered at its start.
pub fn elf(a: &Asm, addr: u32, bss: u32) -> Vec<u8> {
    let code = a.bytes();
    let mut f = b"\x7fELF\x01\x01\x01\0\0\0\0\0\0\0\0\0".to_vec();
    let half = |f: &mut Vec<u8>, v: u16| f.extend(v.to_le_bytes());
    let word = |f: &mut Vec<u8>, v: u32| f.extend(v.to_le_bytes());
    half(&mut f, 2); // ET_EXEC
    half(&mut f, 243); // EM_RISCV
    for v in [1, addr, 52, 0, 0] {
        word(&mut f, v); // version, entry, phoff, shoff, flags
    }
    for v in [52, 32, 1, 40, 0, 0] {
        half(&mut f, v); // ehsize, phentsize, phnum, shentsize, shnum, shstrndx
    }
    let size = code.len() as u32;
    for v in [1, 84, addr, addr, size, size + bss, 7, 4096] {
        word(&mut f, v);
    }
    f.extend(code);
    f
}
