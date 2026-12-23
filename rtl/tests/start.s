# Entry point and trap entry for the C test programs: M mode, stack, `trap(cause, epc)` in C.
    .section .text.init
    .globl _start
_start:
    la   sp, stack_top
    la   t0, trap_entry
    csrw mtvec, t0
    call main
    li   a0, 0
    j    finish

    .globl finish              # finish(line): 0 = pass, else failure code
finish:
    li   t0, 0x100000
    li   t1, 0x5555
    beqz a0, 1f
    slli a0, a0, 16
    li   t1, 0x3333
    or   t1, t1, a0
1:  sw   t1, 0(t0)
2:  j    2b

    .balign 4
trap_entry:
    csrw mscratch, sp
    addi sp, sp, -80
    sw   ra, 0(sp)
    sw   t0, 4(sp)
    sw   t1, 8(sp)
    sw   t2, 12(sp)
    sw   a0, 16(sp)
    sw   a1, 20(sp)
    sw   a2, 24(sp)
    sw   a3, 28(sp)
    sw   a4, 32(sp)
    sw   a5, 36(sp)
    sw   a6, 40(sp)
    sw   a7, 44(sp)
    sw   t3, 48(sp)
    sw   t4, 52(sp)
    sw   t5, 56(sp)
    sw   t6, 60(sp)
    csrr a0, mcause
    csrr a1, mepc
    call trap
    csrw mepc, a0
    lw   ra, 0(sp)
    lw   t0, 4(sp)
    lw   t1, 8(sp)
    lw   t2, 12(sp)
    lw   a0, 16(sp)
    lw   a1, 20(sp)
    lw   a2, 24(sp)
    lw   a3, 28(sp)
    lw   a4, 32(sp)
    lw   a5, 36(sp)
    lw   a6, 40(sp)
    lw   a7, 44(sp)
    lw   t3, 48(sp)
    lw   t4, 52(sp)
    lw   t5, 56(sp)
    lw   t6, 60(sp)
    addi sp, sp, 80
    mret

    .bss
    .balign 16
    .skip 4096
stack_top:
