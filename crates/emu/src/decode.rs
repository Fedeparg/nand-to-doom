//! Instruction decoder: 32-bit words to the compact form the interpreter loop runs.
use n2d_defs::N2D_PAGE_SIZE;

pub const PAGE_WORDS: usize = (N2D_PAGE_SIZE / 4) as usize;
/// Index of the scratch register that swallows writes to x0.
pub const SINK: u8 = 32;

/// Handler selector. The `*L` branch/jump forms have a target inside the same page.
#[repr(u8)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Code {
    /// Not decoded yet (must be 0: pages start zeroed).
    Undecoded = 0,
    /// Sentinel after the last word of a page.
    PageEnd,
    Illegal,
    Nop,
    /// `lui`, `auipc` (page-relative part resolved in the loop).
    Li, Auipc,
    Jal, JalL, Jalr,
    Beq, Bne, Blt, Bge, Bltu, Bgeu,
    BeqL, BneL, BltL, BgeL, BltuL, BgeuL,
    Lb, Lh, Lw, Lbu, Lhu,
    Sb, Sh, Sw,
    Addi, Slti, Sltiu, Xori, Ori, Andi, Slli, Srli, Srai,
    Add, Sub, Sll, Slt, Sltu, Xor, Srl, Sra, Or, And,
    Mul, Mulh, Mulhsu, Mulhu, Div, Divu, Rem, Remu,
    /// LR/SC/AMO: `imm` holds the raw instruction.
    Amo,
    /// Everything in the SYSTEM opcode: `imm` holds the raw instruction.
    System,
}

/// Decoded instruction. `imm` depends on `code`: the immediate, the raw word (`Illegal`, `Amo`,
/// `System`) or, for the `*L` forms, the distance to the target in instructions.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Op {
    pub code: Code,
    pub rd: u8,
    pub rs1: u8,
    pub rs2: u8,
    pub imm: u32,
}

pub const UNDECODED: Op = Op { code: Code::Undecoded, rd: 0, rs1: 0, rs2: 0, imm: 0 };
pub const PAGE_END: Op = Op { code: Code::PageEnd, rd: 0, rs1: 0, rs2: 0, imm: 0 };

pub fn imm_i(i: u32) -> u32 {
    (i as i32 >> 20) as u32
}
pub fn imm_s(i: u32) -> u32 {
    ((i as i32 >> 25) << 5) as u32 | (i >> 7 & 0x1f)
}
fn imm_b(i: u32) -> u32 {
    ((i as i32 >> 31) << 12) as u32 | (i >> 7 & 1) << 11 | (i >> 25 & 0x3f) << 5 | (i >> 8 & 0xf) << 1
}
fn imm_j(i: u32) -> u32 {
    ((i as i32 >> 31) << 20) as u32 | (i >> 12 & 0xff) << 12 | (i >> 20 & 1) << 11 | (i >> 21 & 0x3ff) << 1
}

/// Decode `insn`, located at word `index` of its page.
pub fn decode(insn: u32, index: usize) -> Op {
    use Code::*;
    let rd = (insn >> 7 & 0x1f) as u8;
    let rs1 = (insn >> 15 & 0x1f) as u8;
    let rs2 = (insn >> 20 & 0x1f) as u8;
    let f3 = insn >> 12 & 7;
    let f7 = insn >> 25;
    let dst = if rd == 0 { SINK } else { rd };
    let op = |code, imm| Op { code, rd: dst, rs1, rs2, imm };
    let illegal = Op { code: Illegal, rd: 0, rs1: 0, rs2: 0, imm: insn };
    // Register-only computations into x0 have no effect at all.
    let alu = |code, imm| if rd == 0 { op(Nop, 0) } else { op(code, imm) };
    // Distance in instructions if the target is aligned and in this page.
    let local = |off: u32| {
        let target = index as i64 + (off as i32 / 4) as i64;
        (off & 3 == 0 && (0..PAGE_WORDS as i64).contains(&target)).then_some((off as i32 / 4) as u32)
    };
    match insn & 0x7f {
        0x37 => alu(Li, insn & 0xffff_f000),
        0x17 => alu(Auipc, insn & 0xffff_f000),
        0x6f => {
            let off = imm_j(insn);
            local(off).map_or(op(Jal, off), |d| op(JalL, d))
        }
        0x67 if f3 == 0 => op(Jalr, imm_i(insn)),
        0x63 => {
            let off = imm_b(insn);
            let (far, near) = match f3 {
                0 => (Beq, BeqL),
                1 => (Bne, BneL),
                4 => (Blt, BltL),
                5 => (Bge, BgeL),
                6 => (Bltu, BltuL),
                7 => (Bgeu, BgeuL),
                _ => return illegal,
            };
            local(off).map_or(op(far, off), |d| op(near, d))
        }
        0x03 => match f3 {
            0 => op(Lb, imm_i(insn)),
            1 => op(Lh, imm_i(insn)),
            2 => op(Lw, imm_i(insn)),
            4 => op(Lbu, imm_i(insn)),
            5 => op(Lhu, imm_i(insn)),
            _ => illegal,
        },
        0x23 => match f3 {
            0 => op(Sb, imm_s(insn)),
            1 => op(Sh, imm_s(insn)),
            2 => op(Sw, imm_s(insn)),
            _ => illegal,
        },
        0x13 => match (f3, f7) {
            (0, _) => alu(Addi, imm_i(insn)),
            (2, _) => alu(Slti, imm_i(insn)),
            (3, _) => alu(Sltiu, imm_i(insn)),
            (4, _) => alu(Xori, imm_i(insn)),
            (6, _) => alu(Ori, imm_i(insn)),
            (7, _) => alu(Andi, imm_i(insn)),
            (1, 0) => alu(Slli, rs2 as u32),
            (5, 0) => alu(Srli, rs2 as u32),
            (5, 0x20) => alu(Srai, rs2 as u32),
            _ => illegal,
        },
        0x33 => match (f7, f3) {
            (0, 0) => alu(Add, 0),
            (0x20, 0) => alu(Sub, 0),
            (0, 1) => alu(Sll, 0),
            (0, 2) => alu(Slt, 0),
            (0, 3) => alu(Sltu, 0),
            (0, 4) => alu(Xor, 0),
            (0, 5) => alu(Srl, 0),
            (0x20, 5) => alu(Sra, 0),
            (0, 6) => alu(Or, 0),
            (0, 7) => alu(And, 0),
            (1, 0) => alu(Mul, 0),
            (1, 1) => alu(Mulh, 0),
            (1, 2) => alu(Mulhsu, 0),
            (1, 3) => alu(Mulhu, 0),
            (1, 4) => alu(Div, 0),
            (1, 5) => alu(Divu, 0),
            (1, 6) => alu(Rem, 0),
            (1, 7) => alu(Remu, 0),
            _ => illegal,
        },
        // Any FENCE is a no-op (one hart, everything in order). FENCE.I too: the decode cache
        // tracks stores precisely.
        0x0f if f3 <= 1 => op(Nop, 0),
        0x2f if f3 == 2 => match insn >> 27 {
            0x02 if rs2 == 0 => op(Amo, insn),
            0x00 | 0x01 | 0x03 | 0x04 | 0x08 | 0x0c | 0x10 | 0x14 | 0x18 | 0x1c => op(Amo, insn),
            _ => illegal,
        },
        0x73 => op(System, insn),
        _ => illegal,
    }
}

/// Destination register of an instruction that retires, 0 if none.
pub fn dest_reg(insn: u32) -> u8 {
    match insn & 0x7f {
        0x37 | 0x17 | 0x6f | 0x67 | 0x03 | 0x13 | 0x33 | 0x2f => (insn >> 7 & 0x1f) as u8,
        0x73 if insn >> 12 & 7 != 0 => (insn >> 7 & 0x1f) as u8,
        _ => 0,
    }
}
