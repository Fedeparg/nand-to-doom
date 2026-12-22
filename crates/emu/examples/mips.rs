//! Interpreter speed on three small loops: `cargo run --release -p n2d-emu --example mips`.
#[path = "../tests/common/mod.rs"]
mod common;
use common::*;
use std::time::Instant;

fn measure(name: &str, a: &Asm) {
    let mut m = machine(a);
    m.run(1_000_000);
    let start = Instant::now();
    m.run(400_000_000);
    println!("{name:<28} {:6.0} MIPS", 400.0 / start.elapsed().as_secs_f64());
}

fn main() {
    // Counted loop of ALU work.
    let mut a = asm();
    a.li(T0, 0x7fff_f000);
    a.ops(&[addi(T0, T0, -1), add(A0, A0, T0), addi(A1, A0, 3), add(A2, A1, A0), bne(T0, 0, -16), jal(0, -20)]);
    measure("alu loop", &a);

    // Copy words between two 64 KiB buffers.
    let mut a = asm();
    a.li(A0, RAM + 0x1_0000).li(A1, RAM + 0x2_0000).li(T0, 0x4000);
    a.ops(&[lw(T1, 0, A0), sw(T1, 0, A1), addi(A0, A0, 4), addi(A1, A1, 4), addi(T0, T0, -1), bne(T0, 0, -20)]);
    a.op(jal(0, -4 * 12));
    measure("copy loop", &a);

    // Calls into another page, with a stack frame.
    let mut a = asm();
    a.li(2, RAM + 0x8000).li(T0, RAM + 0x1000).ops(&[jalr(RA, T0, 0), jal(0, -4)]);
    a.at(0x1000).ops(&[addi(2, 2, -16), sw(RA, 12, 2), sw(A0, 8, 2), addi(A0, A0, 1), lbu(A1, 8, 2), lw(RA, 12, 2)]);
    a.ops(&[addi(2, 2, 16), jalr(0, RA, 0)]);
    measure("cross-page calls", &a);
}
