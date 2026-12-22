/* Kernel entry. Runs in M mode at N2D_RAM_BASE (must be the first object of
 * the link), sets the machine up for S mode and never comes back to M mode.
 * Nothing is assumed about register contents. */
#include "layout.h"

    .section .text
    .globl _start
    .type _start, @function
_start:
    csrw mie, zero
    csrw satp, zero
    la t0, m_unexpected
    csrw mtvec, t0

    /* clear .bss (the boot stack lives there) */
    la t0, __bss_start
    la t1, _end
1:  bgeu t0, t1, 3f
    andi t2, t0, 3
    beqz t2, 2f
    sb zero, 0(t0)
    addi t0, t0, 1
    j 1b
2:  sw zero, 0(t0)              /* .bss is padded to a word by the page array that follows */
    addi t0, t0, 4
    j 1b
3:

    /* Probe the N2D SYSINFO device; on other machines the load faults. */
    li s0, 0
    la t0, probe_done
    csrw mtvec, t0
    li t1, N2D_SYSINFO_BASE
    lw s0, N2D_SYSINFO_MAGIC(t1)
    .balign 4
probe_done:
    la t0, m_unexpected
    csrw mtvec, t0

    /* Every exception except ecall-from-S/M, and all S interrupts, go to S mode. */
    li t0, 0xb1ff
    csrw medeleg, t0
    li t0, 0x222
    csrw mideleg, t0
    li t0, 0x80000000           /* STCE: S mode owns stimecmp */
    csrw CSR_MENVCFGH, t0
    li t0, 7
    csrw mcounteren, t0
    csrw scounteren, t0

    li t0, 0x800                /* MPP = S, interrupts off */
    csrw mstatus, t0
    la t0, s_entry
    csrw mepc, t0
    mret

s_entry:
    la t0, early_trap
    csrw stvec, t0
    csrw sscratch, zero
    li t0, -1
    csrw CSR_STIMECMP, t0
    csrw CSR_STIMECMPH, t0
    csrw sie, zero
    la sp, boot_stack_top
    mv a0, s0
    call kernel_start
1:  j 1b

/* Leave the boot stack for good: continue in fn on another stack. */
    .globl call_on_stack
call_on_stack:                  /* (u32 stack_top, void (*fn)(void)) */
    mv sp, a0
    li ra, 0
    jr a1

/* A trap reached M mode: the kernel is broken beyond a normal panic. */
    .balign 4
m_unexpected:
    li t0, N2D_UART_BASE
    la t1, m_text
1:  lbu t2, 0(t1)
    beqz t2, 2f
    sb t2, 0(t0)
    addi t1, t1, 1
    j 1b
2:  csrr s0, mcause
    call m_hex
    csrr s0, mepc
    call m_hex
    csrr s0, mtval
    call m_hex
    li t2, 10
    sb t2, 0(t0)
    li t0, N2D_TEST_BASE
    li t1, (N2D_TEST_FAIL | (HALT_MTRAP << 16))
    sw t1, 0(t0)
3:  j 3b

m_hex:                          /* print s0 through the UART at t0 */
    li t2, 32
    sb t2, 0(t0)
    li t3, 28
1:  srl t2, s0, t3
    andi t2, t2, 15
    li t4, 10
    bltu t2, t4, 2f
    addi t2, t2, 39
2:  addi t2, t2, 48
    sb t2, 0(t0)
    addi t3, t3, -4
    bgez t3, 1b
    ret

/* Traps before paging and the real trap vector are up. */
    .balign 4
early_trap:
    la sp, boot_stack_top
    csrr a0, scause
    csrr a1, sepc
    csrr a2, stval
    call early_panic
1:  j 1b

    .section .rodata
m_text:
    .asciz "\npanic: trap to M mode: mcause mepc mtval ="

    .bss
    .balign 16
    .globl boot_stack
boot_stack:
    .space 8192
    .globl boot_stack_top
boot_stack_top:
    .space 16
