//! Whole-machine tests: the time model, traps, translation, devices seen from the guest.
mod common;
use common::*;
use n2d_defs::*;
use n2d_emu::machine::{EVENT_INPUT, EVENT_UART};
use n2d_emu::Status;

const HANDLER: u32 = 0x400;
const MIE_BIT: u32 = 8;

/// Handler at RAM+0x400: s0 = mtime at entry, a0 = mcause, a1 = mepc, a2 = mtval, then halt.
fn with_handler(a: &mut Asm) {
    a.at(HANDLER)
        .ops(&[csrrs(S0, 0xc01, 0), csrrs(A0, 0x342, 0), csrrs(A1, 0x341, 0), csrrs(A2, 0x343, 0)])
        .halt();
}

// ---------------------------------------------------------------- time

#[test]
fn mtime_counts_retired_instructions() {
    let mut a = asm();
    a.op(csrrs(A0, 0xc01, 0)).nops(3).op(csrrs(A1, 0xc01, 0)).op(csrrs(A2, 0xb02, 0));
    a.li(T0, N2D_CLINT_MTIME).op(lw(A3, 0, T0)).halt();
    let m = run(&a);
    assert_eq!(m.reg(A0) as u64, START);
    assert_eq!(m.reg(A1), m.reg(A0) + 4);
    assert_eq!(m.reg(A2), m.reg(A1) + 1);
    assert_eq!(m.reg(A3), m.reg(A2) + 3);
    // The finisher store retires; nothing runs after it.
    assert_eq!(m.mtime(), START + 9 + 5);
}

#[test]
fn traps_do_not_retire() {
    let mut a = asm();
    a.csr(0x305, RAM + HANDLER).op(ECALL);
    with_handler(&mut a);
    let m = run(&a);
    assert_eq!((m.reg(A0), m.reg(A1), m.reg(A2)), (11, RAM + 12, 0));
    assert_eq!(m.reg(S0) as u64, START + 3);
}

#[test]
fn mtime_is_read_only() {
    let mut a = asm();
    a.poke(N2D_CLINT_MTIME, 0x1234_5678).op(csrrs(A0, 0xc01, 0)).halt();
    assert_eq!(run(&a).reg(A0) as u64, START + 5);
}

fn timer_program(deadline: u32) -> Asm {
    let mut a = asm();
    a.csr(0x305, RAM + HANDLER);
    a.poke(N2D_CLINT_MTIMECMP + 4, 0).poke(N2D_CLINT_MTIMECMP, deadline);
    a.csr(0x304, 1 << 7).csr(0x300, MIE_BIT);
    a.nops(150);
    with_handler(&mut a);
    a
}

#[test]
fn timer_interrupt_at_exact_boundary() {
    for deadline in [40, 41, 77, 100] {
        let m = run(&timer_program(deadline));
        assert_eq!(m.reg(A0), 0x8000_0007);
        // Taken as soon as `deadline` instructions have retired, before the next one.
        assert_eq!(m.reg(S0), deadline);
        assert_eq!(m.reg(A1) as u64, RAM as u64 + 4 * (deadline as u64 - START));
    }
}

#[test]
fn enabling_with_interrupt_pending_traps_before_the_next_instruction() {
    let m = run(&timer_program(0));
    assert_eq!(m.reg(A1), RAM + 4 * 19); // 3 + 5 + 5 + 3 + 3
}

#[test]
fn slicing_is_invisible() {
    let run_with = |slice: u32| {
        let mut m = machine(&timer_program(97));
        m.event_at(50, EVENT_INPUT, 1);
        while m.run(slice) == Status::Budget {}
        (0..32).map(|i| m.reg(i)).chain([m.mtime() as u32, m.csr(0x300), m.csr(0x344)]).collect::<Vec<_>>()
    };
    let whole = run_with(1 << 30);
    for slice in [1, 2, 7, 64] {
        assert_eq!(run_with(slice), whole, "slice {slice}");
    }
}

#[test]
fn wfi_jumps_to_the_deadline() {
    let mut a = asm();
    a.poke(N2D_CLINT_MTIMECMP + 4, 0).poke(N2D_CLINT_MTIMECMP, 1000).csr(0x304, 1 << 7);
    a.ops(&[WFI, csrrs(A0, 0xc01, 0), csrrs(A1, 0xb02, 0), csrrs(A2, 0x344, 0)]).halt();
    let m = run(&a);
    // MIE is off: execution goes on after the WFI, exactly when the timer fires.
    assert_eq!(m.reg(A0), 1000);
    assert_eq!(m.reg(A1) as u64, START + 5 + 5 + 3 + 1 + 1); // idle ticks do not retire
    assert_eq!(m.reg(A2), 1 << 7);
}

#[test]
fn wfi_with_something_pending_does_not_wait() {
    let mut a = asm();
    a.poke(N2D_CLINT_MSIP, 1).csr(0x304, 1 << 3).ops(&[WFI, csrrs(A0, 0xc01, 0)]).halt();
    assert_eq!(run(&a).reg(A0) as u64, START + 5 + 3 + 1);
}

#[test]
fn wfi_budget_covers_idle_time() {
    let mut a = asm();
    a.poke(N2D_CLINT_MTIMECMP + 4, 0).poke(N2D_CLINT_MTIMECMP, 1000).csr(0x304, 1 << 7);
    a.op(WFI).halt();
    let mut m = machine(&a);
    assert_eq!(m.run(500), Status::Budget);
    assert_eq!(m.mtime(), 500);
    assert_eq!(m.run(499), Status::Budget);
    assert_eq!((m.mtime(), m.retired()), (999, START + 14));
    assert_eq!(m.run(500), Status::HaltOk);
    assert_eq!(m.mtime(), 1005);
}

#[test]
fn idle_forever_is_reported_and_advance_moves_time() {
    let mut a = asm();
    a.csr(0x304, 1 << 11).op(WFI).halt();
    let mut m = machine(&a);
    assert_eq!(m.run(100_000), Status::Idle);
    assert_eq!(m.mtime(), START + 4);
    m.advance(10_000_000);
    assert_eq!(m.mtime(), START + 4 + 10_000_000);
    assert_eq!(m.run(5), Status::Idle);
}

#[test]
fn advance_only_moves_an_idle_machine_and_stops_at_the_wake_up() {
    let mut a = asm();
    a.poke(N2D_CLINT_MTIMECMP + 4, 0).poke(N2D_CLINT_MTIMECMP, 3_000_000).csr(0x304, 1 << 7).op(WFI).halt();
    let mut m = machine(&a);
    m.advance(50);
    assert_eq!(m.mtime(), 0);
    m.run(20);
    m.advance(u32::MAX);
    assert_eq!(m.mtime(), 3_000_000);
}

#[test]
fn events_become_visible_at_their_stamp() {
    let mut a = asm();
    a.li(T0, N2D_INPUT_BASE);
    // Poll COUNT until it is not zero, noting the time of the successful read.
    a.ops(&[csrrs(S0, 0xc01, 0), lw(A0, 0, T0), beq(A0, 0, -8), lw(A1, 4, T0), lw(A2, 4, T0)]).halt();
    for stamp in 100..106u64 {
        let mut m = machine(&a);
        m.event_at(stamp, EVENT_INPUT, 0x0100_0004);
        assert_eq!(m.run(10_000), Status::HaltOk);
        assert_eq!((m.reg(A0), m.reg(A1), m.reg(A2)), (1, 0x0100_0004, 0));
        // s0 + 1 = instructions retired before the load: the first load with that >= stamp sees it.
        let seen = m.reg(S0) as u64 + 1;
        assert!(seen >= stamp && seen < stamp + 3, "stamp {stamp} seen {seen}");
    }
}

#[test]
fn uart_event_wakes_wfi_through_the_plic() {
    let mut a = asm();
    a.csr(0x305, RAM + HANDLER);
    a.poke(N2D_PLIC_BASE + 4 * N2D_IRQ_UART, 1).poke(N2D_PLIC_BASE + 0x2000, 1 << N2D_IRQ_UART);
    a.li(T0, N2D_UART_BASE).ops(&[addi(T1, 0, 1), sb(T1, 1, T0)]);
    a.csr(0x304, 1 << 11).csr(0x300, MIE_BIT);
    a.op(WFI).nops(4);
    a.at(HANDLER).ops(&[csrrs(S0, 0xc01, 0), csrrs(A0, 0x342, 0), lbu(A1, 0, T0), lbu(A2, 5, T0)]);
    a.li(T2, N2D_PLIC_BASE + 0x20_0004).ops(&[lw(A3, 0, T2), sw(A3, 0, T2), csrrs(S1, 0x344, 0)]).halt();
    let mut m = machine(&a);
    m.event_at(5000, EVENT_UART, b'k' as u32);
    assert_eq!(m.run(100_000), Status::HaltOk);
    assert_eq!((m.reg(S0), m.reg(A0), m.reg(A1)), (5000, 0x8000_000b, b'k' as u32));
    assert_eq!(m.reg(A2), 0x60);
    // The byte was read before the claim, so the level had already dropped.
    assert_eq!((m.reg(A3), m.reg(S1)), (0, 0));
}

#[test]
fn a_frame_in_the_instant_of_a_timer_interrupt_wins() {
    let mut a = asm();
    a.csr(0x305, RAM + HANDLER);
    a.poke(N2D_PLIC_BASE + 4 * N2D_IRQ_NET, 1).poke(N2D_PLIC_BASE + 0x2000, 1 << N2D_IRQ_NET);
    a.poke(N2D_NET_BASE + N2D_NET_CTRL, 1);
    a.poke(N2D_CLINT_MTIMECMP + 4, 0).poke(N2D_CLINT_MTIMECMP, 200);
    a.csr(0x304, 1 << 11 | 1 << 7).csr(0x300, MIE_BIT).nops(200);
    with_handler(&mut a);
    // The external interrupt has priority, but only if the frame is there at 200; however the run is sliced.
    for (stamp, time, cause) in [(199, 199, 11), (200, 200, 11), (201, 200, 7)] {
        for slice in [1, 7, 200, 10_000] {
            let mut m = machine(&a);
            m.net_receive_at(stamp, vec![0x5a; 60]);
            while m.run(slice) == Status::Budget {}
            assert_eq!((m.reg(S0), m.reg(A0)), (time, 0x8000_0000 | cause), "stamp {stamp}, slices of {slice}");
        }
    }
}

#[test]
fn vblank_interrupt_on_the_period() {
    let mut a = asm();
    a.csr(0x305, RAM + HANDLER);
    a.poke(N2D_PLIC_BASE + 4 * N2D_IRQ_FB, 1).poke(N2D_PLIC_BASE + 0x2000, 1 << N2D_IRQ_FB);
    a.poke(N2D_FB_BASE + N2D_FB_VBL_CTRL, 1).csr(0x304, 1 << 11).csr(0x300, MIE_BIT).ops(&[WFI, jal(0, -4)]);
    with_handler(&mut a);
    let mut m = machine_with(&a, 60 * 700);
    assert_eq!(m.run(100_000), Status::HaltOk);
    assert_eq!((m.reg(S0), m.reg(A0)), (700, 0x8000_000b));
}

#[test]
fn audio_level_follows_mtime_and_watermark_wakes() {
    let mut a = asm();
    a.csr(0x305, RAM + HANDLER);
    a.poke(N2D_PLIC_BASE + 4 * N2D_IRQ_AUDIO, 1).poke(N2D_PLIC_BASE + 0x2000, 1 << N2D_IRQ_AUDIO);
    a.li(T0, N2D_AUDIO_BASE).li(T1, 0x0002_0001);
    a.ops(&[sw(T1, 4, T0); 4]).ops(&[addi(T1, 0, 3), sw(T1, 12, T0), addi(T1, 0, 1), sw(T1, 16, T0)]);
    a.csr(0x304, 1 << 11).csr(0x300, MIE_BIT).ops(&[WFI, jal(0, -4)]);
    with_handler(&mut a);
    let mut m = machine_with(&a, 22050 * 100); // one frame per 100 ticks
    assert_eq!(m.run(100_000), Status::HaltOk);
    assert_eq!(m.reg(S0), 200); // 4 -> 3 at 100, 3 -> 2 < 3 at 200
    m.audio_sync();
    assert_eq!(m.audio.played, [0x0002_0001; 2]);
}

#[test]
fn supervisor_timer_with_sstc() {
    let mut a = asm();
    a.csr(0x105, RAM + HANDLER | 1).csr(0x303, 1 << 5).csr(0x31a, 1 << 31).csr(0x306, 2);
    a.csr(0x341, RAM + 0x200).csr(0x300, 1 << 11).op(MRET);
    a.at(0x200).csr(0x15d, 0).csr(0x14d, 0x300).csr(0x104, 1 << 5).csr(0x100, 2).ops(&[WFI, jal(0, -4)]);
    a.at(HANDLER + 4 * 5).ops(&[csrrs(S0, 0xc01, 0), csrrs(A0, 0x142, 0), csrrs(A1, 0x100, 0), csrrs(A2, 0x144, 0)]);
    a.halt();
    let m = run(&a);
    assert_eq!((m.reg(S0), m.reg(A0)), (0x300, 0x8000_0005));
    assert_eq!((m.reg(A1), m.reg(A2)), (0x120, 1 << 5)); // SPP = S, SPIE; STIP
}

#[test]
fn counter_writes() {
    let mut a = asm();
    a.csr(0xb02, 100).op(csrrs(A0, 0xb02, 0)).op(csrrs(A1, 0xc02, 0));
    a.li(T0, u32::MAX).ops(&[csrrw(0, 0xb80, 0), csrrw(0, 0xb00, T0), csrrs(A2, 0xb00, 0), csrrs(A3, 0xb00, 0), csrrs(S1, 0xb80, 0)]);
    a.halt();
    let m = run(&a);
    assert_eq!((m.reg(A0), m.reg(A1)), (100, 101));
    assert_eq!((m.reg(A2), m.reg(A3), m.reg(S1)), (u32::MAX, 0, 1));
}

#[test]
fn a_trap_loop_does_not_hang_the_host() {
    let mut a = asm();
    a.csr(0x305, RAM + 12).op(0xffff_ffff);
    let mut m = machine(&a);
    assert_eq!(m.run(10_000), Status::Budget);
    assert_eq!((m.mtime(), m.csr(0x342), m.csr(0x343)), (START + 3, 2, 0xffff_ffff));
}

// ---------------------------------------------------------------- traps

/// Cause, epc offset and tval of the trap that `body` raises; `body` starts at RAM + 12.
fn trap_of(body: &[u32]) -> (u32, u32, u32) {
    let mut a = asm();
    a.csr(0x305, RAM + HANDLER).ops(body);
    with_handler(&mut a);
    let m = run(&a);
    (m.reg(A0), m.reg(A1).wrapping_sub(RAM + 12), m.reg(A2))
}

#[test]
fn synchronous_exceptions() {
    let uart = lui(T0, N2D_UART_BASE);
    assert_eq!(trap_of(&[EBREAK]), (3, 0, 0));
    assert_eq!(trap_of(&[0]), (2, 0, 0));
    assert_eq!(trap_of(&[csrrs(A0, 0x3a0, 0)]), (2, 0, csrrs(A0, 0x3a0, 0))); // no PMP
    assert_eq!(trap_of(&[csrrw(0, 0xf14, T0)]).0, 2); // read-only
    assert_eq!(trap_of(&[csrrw(0, 0xc01, 0)]).0, 2);
    assert_eq!(trap_of(&[lw(A0, 2, 0)]), (4, 0, 2));
    assert_eq!(trap_of(&[sw(A0, 1, 0)]), (6, 0, 1));
    assert_eq!(trap_of(&[addi(T0, 0, 6), lr(A0, T0)]), (4, 4, 6));
    assert_eq!(trap_of(&[addi(T0, 0, 6), amoadd(A0, 0, T0)]), (6, 4, 6));
    assert_eq!(trap_of(&[lw(A0, 0, 0)]), (5, 0, 0));
    assert_eq!(trap_of(&[sw(A0, 0, 0)]), (7, 0, 0));
    assert_eq!(trap_of(&[lui(T0, 0x1000), lw(A0, 0, T0), sw(A0, 0, T0)]), (7, 8, 0x1000)); // ROM
    assert_eq!(trap_of(&[uart, lw(A0, 0, T0)]), (5, 4, N2D_UART_BASE)); // byte registers
    assert_eq!(trap_of(&[uart, lbu(A0, 7, T0), lbu(A0, 8, T0)]), (5, 8, N2D_UART_BASE + 8));
    assert_eq!(trap_of(&[lui(T0, N2D_CLINT_BASE), lh(A0, 0, T0)]).0, 5);
    assert_eq!(trap_of(&[lui(T0, N2D_BLK_BASE), sb(A0, 0, T0)]).0, 7);
    assert_eq!(trap_of(&[lui(T0, N2D_CLINT_BASE), amoadd(A0, 0, T0)]).0, 7);
    assert_eq!(trap_of(&[jalr(RA, 0, 4)]), (1, 4u32.wrapping_sub(RAM + 12), 4));
}

#[test]
fn misaligned_jumps_trap_on_the_jump_and_do_not_link() {
    let mut a = asm();
    a.csr(0x305, RAM + HANDLER).ops(&[addi(RA, 0, 7), beq(RA, 0, 6), addi(T0, 0, 0), jalr(RA, T0, 3)]);
    with_handler(&mut a);
    let m = run(&a);
    assert_eq!((m.reg(A0), m.reg(A1), m.reg(A2), m.reg(RA)), (0, RAM + 24, 2, 7));
    assert_eq!(trap_of(&[beq(0, 0, 6)]), (0, 0, RAM + 12 + 6));
    assert_eq!(trap_of(&[jal(RA, 10)]), (0, 0, RAM + 12 + 10));
}

#[test]
fn interrupt_priority_and_vectoring() {
    let mut a = asm();
    a.csr(0x305, RAM + HANDLER | 1).poke(N2D_CLINT_MSIP, 1);
    a.poke(N2D_CLINT_MTIMECMP + 4, 0).poke(N2D_CLINT_MTIMECMP, 0);
    a.csr(0x344, 1 << 1 | 1 << 5 | 1 << 9).csr(0x304, 0xaaa).csr(0x300, MIE_BIT);
    a.at(HANDLER + 4 * 3).op(csrrs(A0, 0x342, 0)).halt();
    assert_eq!(run(&a).reg(A0), 0x8000_0003); // MSI before MTI, SEI, SSI, STI
}

/// Causes of all interrupts taken by a program where all six are pending and enabled, and whose
/// handlers disable the one they get. `deleg` = mideleg; the program drops to S with `sie`.
fn interrupts_in_order(deleg: u32, sie: bool) -> Vec<(u32, u8)> {
    let mut a = asm();
    a.csr(0x305, RAM + HANDLER).csr(0x105, RAM + HANDLER + 0x100).csr(0x303, deleg);
    a.poke(N2D_CLINT_MSIP, 1).poke(N2D_CLINT_MTIMECMP + 4, 0).poke(N2D_CLINT_MTIMECMP, 0);
    a.poke(N2D_PLIC_BASE + 4 * N2D_IRQ_AUDIO, 1).poke(N2D_PLIC_BASE + 0x2000, 1 << N2D_IRQ_AUDIO);
    a.poke(N2D_AUDIO_BASE + N2D_AUDIO_WATERMARK, 1).poke(N2D_AUDIO_BASE + N2D_AUDIO_CTRL, 1);
    a.csr(0x344, 0x222).csr(0x304, 0xaaa).csr(0x341, RAM + 0x300);
    a.csr(0x300, 1 << 11 | 1 << 7 | if sie { 2 } else { 0 }).op(MRET);
    a.at(0x300).nops(4).halt();
    for (at, cause, ie, ret) in [(HANDLER, 0x342, 0x304, MRET), (HANDLER + 0x100, 0x142, 0x104, SRET)] {
        // sll t0, 1 << cause
        a.at(at).ops(&[csrrs(T1, cause, 0), addi(T0, 0, 1), T1 << 20 | T0 << 15 | 1 << 12 | T0 << 7 | 0x33]);
        a.ops(&[csrrc(0, ie, T0), ret]);
    }
    let mut m = machine(&a);
    m.set_trace(true);
    assert_eq!(m.run(10_000), Status::HaltOk);
    m.take_trace(usize::MAX).iter().filter(|r| r.kind == n2d_cosim::KIND_TRAP).map(|r| (r.cause & 0xff, r.prv)).collect()
}

#[test]
fn interrupts_are_taken_in_the_order_of_the_spec() {
    let all_m = [11, 3, 7, 9, 1, 5].map(|c| (c, 3));
    assert_eq!(interrupts_in_order(0, true), all_m);
    assert_eq!(interrupts_in_order(0, false), all_m); // S cannot hold back what belongs to M
    // What M keeps comes first, whatever its place in the list.
    assert_eq!(interrupts_in_order(0x222, true), [(11, 3), (3, 3), (7, 3), (9, 1), (1, 1), (5, 1)]);
    assert_eq!(interrupts_in_order(0x200, true), [(11, 3), (3, 3), (7, 3), (1, 3), (5, 3), (9, 1)]);
    assert_eq!(interrupts_in_order(0x222, false), [(11, 3), (3, 3), (7, 3)]);
}

#[test]
fn csr_warl_behaviour() {
    let mut a = asm();
    a.li(T0, u32::MAX);
    let regs = [0x300, 0x302, 0x303, 0x304, 0x305, 0x306, 0x31a, 0x30a, 0x310, 0x301, 0x341, 0x180];
    for (i, csr) in regs.iter().enumerate() {
        a.ops(&[csrrw(0, *csr, T0), csrrs(16 + i as u32, *csr, 0)]);
    }
    a.csr(0x180, 0).csr(0x300, 2 << 11).op(csrrs(A0, 0x300, 0)).halt();
    let m = run(&a);
    let got: Vec<u32> = (0..regs.len() as u32).map(|i| m.reg(16 + i)).collect();
    assert_eq!(
        got,
        [0x007e_19aa, 0xb3ff, 0x222, 0xaaa, 0xffff_fffd, 7, 1 << 31, 0, 0, 0x4014_1101, 0xffff_fffc, 0x803f_ffff]
    );
    assert_eq!(m.reg(A0), 3 << 11); // MPP = 2 is not a mode: unchanged
    assert_eq!((m.csr(0xf11), m.csr(0xf12), m.csr(0xf13), m.csr(0xf14)), (0, 0x4e32_4431, 1, 0));
}

#[test]
fn arithmetic_corner_cases() {
    let mut a = asm();
    a.li(T0, 0x8000_0000).li(T1, u32::MAX);
    a.ops(&[div(16, T0, T1), rem(17, T0, T1), div(18, T0, 0), rem(19, T0, 0), mulhsu(20, T1, T1)]);
    a.op(addi(0, 0, 5)).op(add(21, 0, 0)).halt();
    let m = run(&a);
    let got: Vec<u32> = (16..22).map(|i| m.reg(i)).collect();
    assert_eq!(got, [0x8000_0000, 0, u32::MAX, 0x8000_0000, u32::MAX, 0]);
}

#[test]
fn lr_sc_reservations() {
    let mut a = asm();
    a.csr(0x305, RAM + 0x300).li(T0, RAM + 0x2000).op(addi(T1, T0, 4)).op(addi(T2, 0, 9));
    a.ops(&[sc(16, T2, T0)]); // no reservation
    a.ops(&[lr(A0, T0), sc(17, T2, T0), sc(18, T2, T0)]); // ok, then used up
    a.ops(&[lr(A0, T0), sc(19, T2, T1)]); // other address
    a.ops(&[lr(A1, T0), ECALL, sc(20, T2, T0)]); // cleared by the trap
    a.ops(&[lw(A2, 4, T0)]).halt();
    a.at(0x300).ops(&[csrrs(T1, 0x341, 0), addi(T1, T1, 4), csrrw(0, 0x341, T1), MRET]);
    let m = run(&a);
    let got: Vec<u32> = (16..21).map(|i| m.reg(i)).collect();
    assert_eq!(got, [1, 0, 1, 1, 1]);
    assert_eq!((m.reg(A0), m.reg(A1), m.reg(A2)), (9, 9, 0));
}

#[test]
fn stores_into_code_take_effect() {
    let mut a = asm();
    // Loop body increments a0 by 1, then patches itself to increment by 16.
    a.li(T0, RAM + 0x100).li(T1, addi(A0, A0, 16)).op(addi(T2, 0, 3)).op(jal(0, 0x100 - 5 * 4 - 4));
    a.at(0x100).ops(&[addi(A0, A0, 1), sw(T1, 0, T0), addi(T2, T2, -1), bne(T2, 0, -12)]).halt();
    assert_eq!(run(&a).reg(A0), 1 + 16 + 16);
    // Many data stores next to the running code: the page changes role without losing any.
    let mut a = asm();
    a.li(T0, RAM + 0x800).li(T1, 1000);
    a.ops(&[lw(A0, 0, T0), addi(A0, A0, 1), sw(A0, 0, T0), addi(T1, T1, -1), bne(T1, 0, -16), lw(A1, 0, T0)]).halt();
    assert_eq!(run(&a).reg(A1), 1000);
}

// ---------------------------------------------------------------- Sv32

const ROOT: u32 = 0x10_0000;
const LEAF: u32 = 0x10_1000;
const V: u32 = 1;
const R: u32 = 2;
const W: u32 = 4;
const X: u32 = 8;
const U: u32 = 16;
const AD: u32 = 0xc0;

fn pte(pa: u32, flags: u32) -> u32 {
    pa >> 12 << 10 | flags
}

/// S-mode program at RAM+0x200 (identity superpage, not U). Virtual 0x4000_0000.. has 4 KiB pages.
fn paged(leaves: &[(u32, u32)], status: u32, body: &[u32]) -> n2d_emu::Machine {
    let mut a = asm();
    a.csr(0x305, RAM + HANDLER).csr(0x180, 1 << 31 | (RAM + ROOT) >> 12);
    a.csr(0x341, RAM + 0x200).csr(0x300, 1 << 11 | status).op(MRET);
    a.at(0x200).li(T0, 0x4000_0000).ops(body);
    with_handler(&mut a);
    let mut m = machine(&a);
    let mut poke = |addr: u32, v: u32| m.load(RAM + addr, &v.to_le_bytes()).unwrap();
    poke(ROOT + (RAM >> 22) * 4, pte(RAM, V | R | W | X | AD));
    poke(ROOT + (0x4000_0000 >> 22) * 4, pte(RAM + LEAF, V));
    for (i, (pa, flags)) in leaves.iter().enumerate() {
        poke(LEAF + i as u32 * 4, pte(RAM + pa, *flags));
    }
    poke(0x2000, 0x1234_5678);
    assert_eq!(m.run(100_000), Status::HaltOk);
    m
}
fn paged_trap(flags: u32, status: u32, body: &[u32]) -> (u32, u32, u32) {
    let m = paged(&[(0x2000, flags)], status, body);
    (m.reg(A0), m.reg(A2), m.reg(16))
}

#[test]
fn sv32_permissions_and_ad_faults() {
    const SUM: u32 = 1 << 18;
    const MXR: u32 = 1 << 19;
    let load = [lw(16, 0, T0), ECALL];
    let store = [sw(T0, 0, T0), ECALL];
    let va = 0x4000_0000;
    assert_eq!(paged_trap(V | R | AD, 0, &load), (9, 0, 0x1234_5678));
    assert_eq!(paged_trap(R | AD, 0, &load), (13, va, 0)); // not valid
    assert_eq!(paged_trap(V | W | AD, 0, &load), (13, va, 0)); // reserved W without R
    assert_eq!(paged_trap(V | R | 0x80, 0, &load), (13, va, 0)); // A = 0
    assert_eq!(paged_trap(V | R | W | 0x40, 0, &load).0, 9); // D = 0 is fine for loads
    assert_eq!(paged_trap(V | R | W | 0x40, 0, &store), (15, va, 0));
    assert_eq!(paged_trap(V | R | AD, 0, &store), (15, va, 0));
    assert_eq!(paged_trap(V | R | W | AD, 0, &store).0, 9);
    assert_eq!(paged_trap(V | R | U | AD, 0, &load), (13, va, 0));
    assert_eq!(paged_trap(V | R | U | AD, SUM, &load), (9, 0, 0x1234_5678));
    assert_eq!(paged_trap(V | X | AD, 0, &load), (13, va, 0));
    assert_eq!(paged_trap(V | X | AD, MXR, &load), (9, 0, 0x1234_5678));
    let jump = [jalr(0, T0, 0)];
    assert_eq!(paged_trap(V | R | AD, 0, &jump), (12, va, 0));
    assert_eq!(paged_trap(V | R | X | U | AD, SUM, &jump), (12, va, 0)); // never fetch from U pages
}

#[test]
fn sv32_physical_address_beyond_memory_is_an_access_fault() {
    let m = paged(&[(0x2000_0000, V | R | AD)], 0, &[lw(16, 0, T0), ECALL]);
    assert_eq!((m.reg(A0), m.reg(A2)), (5, 0x4000_0000));
}

#[test]
fn sfence_makes_pte_changes_visible() {
    let mut body = vec![lw(16, 0, T0)];
    let mut a = asm();
    a.poke(RAM + LEAF, pte(RAM + 0x3000, V | R | AD));
    body.extend(&a.0);
    body.extend([SFENCE | T0 << 15, lw(17, 0, T0)]); // by address
    let mut a = asm();
    a.poke(RAM + LEAF, 0);
    body.extend(&a.0);
    body.extend([SFENCE, lw(18, 0, T0)]);
    let m = paged(&[(0x2000, V | R | AD)], 0, &body);
    assert_eq!((m.reg(16), m.reg(17), m.reg(A0), m.reg(A2)), (0x1234_5678, 0, 13, 0x4000_0000));
}

#[test]
fn reserved_bits_in_a_page_table_pointer_fault() {
    // Privileged spec 4.3.1: D, A and U are reserved in non-leaf PTEs; 4.3.2 step 3: page fault.
    for (bits, cause) in [(0, 9), (0x320, 9), (0x10, 13), (0x40, 13), (0x80, 13)] {
        let mut a = asm();
        a.poke(RAM + ROOT + (0x4000_0000 >> 22) * 4, pte(RAM + LEAF, V | bits));
        a.ops(&[SFENCE, lw(16, 0, T0), ECALL]);
        let m = paged(&[(0x2000, V | R | AD)], 0, &a.0);
        assert_eq!(m.reg(A0), cause, "bits {bits:#x}");
    }
}

#[test]
fn trace_shows_the_instruction_that_ran() {
    // Code that unmaps its own page and goes on without SFENCE.VMA runs from the TLB.
    let mut a = asm();
    a.csr(0x305, RAM + HANDLER).csr(0x180, 1 << 31 | (RAM + ROOT) >> 12);
    a.csr(0x341, 0x4000_0000).csr(0x300, 1 << 11).li(T1, RAM + LEAF).op(MRET);
    with_handler(&mut a);
    let mut m = machine(&a);
    let mut poke = |addr: u32, v: u32| m.load(RAM + addr, &v.to_le_bytes()).unwrap();
    poke(ROOT + (RAM >> 22) * 4, pte(RAM, V | R | W | X | AD));
    poke(ROOT + (0x4000_0000 >> 22) * 4, pte(RAM + LEAF, V));
    poke(LEAF, pte(RAM + 0x2000, V | X | AD));
    for (i, insn) in [sw(0, 0, T1), addi(A3, 0, 7), ECALL].into_iter().enumerate() {
        poke(0x2000 + 4 * i as u32, insn);
    }
    m.set_trace(true);
    assert_eq!(m.run(1000), Status::HaltOk);
    assert_eq!(m.reg(A3), 7);
    let t = m.take_trace(usize::MAX);
    let r = t.iter().find(|r| r.pc == 0x4000_0004).unwrap();
    assert_eq!(r.to_string(), format!("1 40000004 {:08x} x13=00000007", addi(A3, 0, 7)));
}

#[test]
fn mprv_uses_the_previous_mode() {
    let mut a = asm();
    a.csr(0x305, RAM + HANDLER).csr(0x180, 1 << 31 | (RAM + ROOT) >> 12).li(T0, 0x4000_0000);
    a.csr(0x300, 1 << 17 | 1 << 11).op(lw(16, 0, T0)).halt();
    with_handler(&mut a);
    let mut m = machine(&a);
    m.load(RAM + ROOT + 0x400, &pte(RAM, V | R | AD).to_le_bytes()).unwrap(); // superpage
    assert_eq!(m.run(1000), Status::HaltOk);
    assert_eq!(m.reg(16), a.0[0]);
}

// ---------------------------------------------------------------- devices from the guest

#[test]
fn sysinfo_and_finisher() {
    let mut a = asm();
    a.li(T0, N2D_SYSINFO_BASE);
    for i in 0..7 {
        a.op(lw(16 + i, 4 * i as i32, T0));
    }
    a.poke(N2D_TEST_BASE, 0x1111).poke(N2D_TEST_BASE, N2D_TEST_FAIL | 42 << 16);
    let mut m = machine(&a);
    m.set_rtc(5); // ignored: deterministic
    assert_eq!(m.run(1000), Status::HaltFail);
    assert_eq!(m.exit_code(), 42);
    let got: Vec<u32> = (16..23).map(|i| m.reg(i)).collect();
    assert_eq!(got, [0x3144_324e, 1, 4 << 20, 100_000_000, 31, 0x6500_0000, 0]);
    assert_eq!(m.run(1000), Status::HaltFail);
}

#[test]
fn reset_keeps_ram_and_restarts() {
    let mut a = asm();
    a.li(T0, RAM + 0x2000).ops(&[lw(A0, 0, T0), addi(A0, A0, 1), sw(A0, 0, T0)]).poke(N2D_TEST_BASE, N2D_TEST_RESET);
    let mut m = machine(&a);
    assert_eq!(m.run(1000), Status::Reset);
    m.reset();
    assert_eq!((m.pc(), m.mtime(), m.prv()), (N2D_ROM_BASE, 0, 3));
    assert_eq!(m.run(1000), Status::Reset);
    assert_eq!(m.reg(A0), 2);
}

#[test]
fn framebuffer_shows_the_last_present() {
    let mut a = asm();
    a.poke(N2D_FB_BASE + N2D_FB_WIDTH, 320).poke(N2D_FB_BASE + N2D_FB_HEIGHT, 200);
    a.poke(N2D_FBMEM_BASE + 319 * 4, 0x0011_2233).poke(N2D_FB_BASE + N2D_FB_PRESENT, 1);
    a.poke(N2D_FBMEM_BASE + 319 * 4, 0x00ff_ffff).halt();
    let m = run(&a);
    let (px, w, h) = m.frame();
    assert_eq!((px.len(), w, h, m.fb.seq), (320 * 200 * 4, 320, 200, 1));
    assert_eq!(px[319 * 4..320 * 4], [0x33, 0x22, 0x11, 0]);
}

#[test]
fn trace_records() {
    let mut a = asm();
    a.csr(0x305, RAM + HANDLER).li(T0, RAM + 0x2000);
    a.ops(&[sb(T0, 1, T0), addi(A0, 0, 3), amoadd(A1, A0, T0), NOP, ECALL]);
    with_handler(&mut a);
    let mut m = machine(&a);
    m.set_trace(true);
    assert_eq!(m.run(1000), Status::HaltOk);
    let t: Vec<String> = m.take_trace(usize::MAX).iter().map(|r| r.to_string()).collect();
    assert_eq!(t[0], "3 00001000 800002b7 x05=80000000");
    assert_eq!(t[1], "3 00001004 00028067");
    assert_eq!(t[7], format!("3 8000001{:x} {:08x} m1[80002001]=00000000", 0x4, sb(T0, 1, T0)));
    assert_eq!(t[9], format!("3 8000001c {:08x} x11=00000000 m4[80002000]=00000003", amoadd(A1, A0, T0)));
    assert_eq!(t[10], "3 80000020 00000013");
    assert_eq!(t[11], "! 0000000b 80000024 00000000 3");
    assert_eq!(t[12], "3 80000400 c0102473 x08=0000000b");
    // Tracing changes nothing.
    let mut plain = machine(&a);
    plain.run(1000);
    assert_eq!((0..32).map(|i| plain.reg(i)).collect::<Vec<_>>(), (0..32).map(|i| m.reg(i)).collect::<Vec<_>>());
    assert_eq!(plain.mtime(), m.mtime());
}
