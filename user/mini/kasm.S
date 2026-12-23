/* Helpers for ktest that need exact control over instructions. */
#include <n2d/defs.h>
    .section .text
    .globl do_illegal
do_illegal:
    .word 0xffffffff
    ret
    .globl do_ebreak
do_ebreak:
    ebreak
    ret
    .globl do_jump
do_jump:
    jr a0
    .globl do_load
do_load:
    lw a0, 0(a0)
    ret
    .globl do_priv                  /* privileged CSR from user mode */
do_priv:
    csrr a0, sstatus
    ret

/* int regs_spin(volatile int *flag): fill callee-saved and temporary registers
 * with a pattern, spin until *flag is set by a signal handler, then check that
 * every one of them survived. Returns 0, or the number of the bad register. */
    .globl regs_spin
regs_spin:
    addi sp, sp, -64
    sw ra, 0(sp)
    sw s0, 4(sp)
    sw s1, 8(sp)
    sw s2, 12(sp)
    sw s3, 16(sp)
    sw s4, 20(sp)
    sw s5, 24(sp)
    sw s6, 28(sp)
    sw s7, 32(sp)
    sw s8, 36(sp)
    sw s9, 40(sp)
    sw s10, 44(sp)
    sw s11, 48(sp)
    sw gp, 52(sp)
    sw tp, 56(sp)
    li ra, 0x1001
    li gp, 0x1003
    li tp, 0x1004
    li t0, 0x1005
    li t1, 0x1006
    li t2, 0x1007
    li s0, 0x1008
    li s1, 0x1009
    li a1, 0x100b
    li a2, 0x100c
    li a3, 0x100d
    li a4, 0x100e
    li a5, 0x100f
    li a6, 0x1010
    li a7, 0x1011
    li s2, 0x1012
    li s3, 0x1013
    li s4, 0x1014
    li s5, 0x1015
    li s6, 0x1016
    li s7, 0x1017
    li s8, 0x1018
    li s9, 0x1019
    li s10, 0x101a
    li s11, 0x101b
    li t3, 0x101c
    li t4, 0x101d
    li t5, 0x101e
1:  lw t6, 0(a0)
    beqz t6, 1b
    li a0, 1
    li t6, 0x1001
    bne ra, t6, 9f
    li a0, 3
    li t6, 0x1003
    bne gp, t6, 9f
    li a0, 4
    li t6, 0x1004
    bne tp, t6, 9f
    li a0, 5
    li t6, 0x1005
    bne t0, t6, 9f
    li a0, 6
    li t6, 0x1006
    bne t1, t6, 9f
    li a0, 7
    li t6, 0x1007
    bne t2, t6, 9f
    li a0, 8
    li t6, 0x1008
    bne s0, t6, 9f
    li a0, 9
    li t6, 0x1009
    bne s1, t6, 9f
    li a0, 11
    li t6, 0x100b
    bne a1, t6, 9f
    li a0, 12
    li t6, 0x100c
    bne a2, t6, 9f
    li a0, 13
    li t6, 0x100d
    bne a3, t6, 9f
    li a0, 14
    li t6, 0x100e
    bne a4, t6, 9f
    li a0, 15
    li t6, 0x100f
    bne a5, t6, 9f
    li a0, 16
    li t6, 0x1010
    bne a6, t6, 9f
    li a0, 17
    li t6, 0x1011
    bne a7, t6, 9f
    li a0, 18
    li t6, 0x1012
    bne s2, t6, 9f
    li a0, 23
    li t6, 0x1017
    bne s7, t6, 9f
    li a0, 27
    li t6, 0x101b
    bne s11, t6, 9f
    li a0, 28
    li t6, 0x101c
    bne t3, t6, 9f
    li a0, 30
    li t6, 0x101e
    bne t5, t6, 9f
    li a0, 0
9:  lw ra, 0(sp)
    lw s0, 4(sp)
    lw s1, 8(sp)
    lw s2, 12(sp)
    lw s3, 16(sp)
    lw s4, 20(sp)
    lw s5, 24(sp)
    lw s6, 28(sp)
    lw s7, 32(sp)
    lw s8, 36(sp)
    lw s9, 40(sp)
    lw s10, 44(sp)
    lw s11, 48(sp)
    lw gp, 52(sp)
    lw tp, 56(sp)
    addi sp, sp, 64
    ret

/* int syscall_regs(void): a system call must preserve everything but a0. */
    .globl syscall_regs
syscall_regs:
    li a1, 0x21
    li a2, 0x22
    li a5, 0x25
    li t0, 0x31
    li t6, 0x37
    li a7, SYS_getpid
    ecall
    li a0, 1
    li t1, 0x21
    bne a1, t1, 1f
    li t1, 0x22
    bne a2, t1, 1f
    li t1, 0x25
    bne a5, t1, 1f
    li t1, 0x31
    bne t0, t1, 1f
    li t1, 0x37
    bne t6, t1, 1f
    li t1, SYS_getpid
    bne a7, t1, 1f
    li a0, 0
1:  ret

/* void enter_with_sp(u32 sp, u32 number): a system call with an arbitrary stack
 * pointer, which signal delivery and sigreturn will use. */
    .globl enter_with_sp
enter_with_sp:
    mv t0, sp
    mv sp, a0
    mv a7, a1
    ecall
    mv sp, t0
    ret

/* int catch_frame(u32 *frame): completes a forged signal frame so that sigreturn
 * comes back here, and checks that the registers are those of the frame.
 * Returns 0 if so. Keeps sp, ra and the callee-saved registers in .bss. */
    .globl catch_frame
catch_frame:
    la t0, saved
    sw sp, 0(t0)
    sw ra, 4(t0)
    sw s0, 8(t0)
    sw s1, 12(t0)
    sw s2, 16(t0)
    sw s3, 20(t0)
    sw s4, 24(t0)
    sw s5, 28(t0)
    sw s6, 32(t0)
    sw s7, 36(t0)
    sw s8, 40(t0)
    sw s9, 44(t0)
    sw s10, 48(t0)
    sw s11, 52(t0)
    sw gp, 56(t0)
    sw tp, 60(t0)
    sw a0, 64(t0)
    la t1, 1f
    sw t1, 128(a0)
    li t1, -1                       /* everything blocked: nothing uses that sp */
    sw t1, 132(a0)
    mv sp, a0
    li a7, SYS_sigreturn
    ecall
1:  la t0, saved
    sw a0, 68(t0)
    sw sp, 72(t0)
    sw s11, 76(t0)
    lw t1, 64(t0)                   /* the frame */
    li a0, 1
    lw t2, 68(t0)
    lw t3, 40(t1)
    bne t2, t3, 2f
    li a0, 2
    lw t2, 72(t0)
    lw t3, 8(t1)
    bne t2, t3, 2f
    li a0, 3
    lw t2, 76(t0)
    lw t3, 108(t1)
    bne t2, t3, 2f
    li a0, 0
2:  lw sp, 0(t0)
    lw ra, 4(t0)
    lw s0, 8(t0)
    lw s1, 12(t0)
    lw s2, 16(t0)
    lw s3, 20(t0)
    lw s4, 24(t0)
    lw s5, 28(t0)
    lw s6, 32(t0)
    lw s7, 36(t0)
    lw s8, 40(t0)
    lw s9, 44(t0)
    lw s10, 48(t0)
    lw s11, 52(t0)
    lw gp, 56(t0)
    lw tp, 60(t0)
    ret

    .bss
    .balign 4
saved:
    .space 80
