/* Program start and raw system calls for the throw-away test programs. */
#include <n2d/defs.h>
    .section .text
    .globl _start
_start:
    lw a0, 0(sp)
    addi a1, sp, 4
    slli a2, a0, 2
    add a2, a2, a1
    addi a2, a2, 4
    andi sp, sp, -16
    call main
    li a7, SYS_exit
    ecall

/* int syscall6(u32 n, u32 a, u32 b, u32 c, u32 d, u32 e, u32 f) */
    .globl syscall6
syscall6:
    mv a7, a0
    mv a0, a1
    mv a1, a2
    mv a2, a3
    mv a3, a4
    mv a4, a5
    mv a5, a6
    ecall
    ret

    .globl sig_restorer
sig_restorer:
    li a7, SYS_sigreturn
    ecall

/* void dprint(int fd, const char *fmt, ...): one write per call */
    .globl dprint
dprint:
    addi sp, sp, -48
    sw ra, 0(sp)
    sw a2, 24(sp)
    sw a3, 28(sp)
    sw a4, 32(sp)
    sw a5, 36(sp)
    sw a6, 40(sp)
    sw a7, 44(sp)
    addi a2, sp, 24
    call vdprint
    lw ra, 0(sp)
    addi sp, sp, 48
    ret

    .globl snprint                  /* int snprint(char *buf, u32 size, const char *fmt, ...) */
snprint:
    addi sp, sp, -48
    sw ra, 0(sp)
    sw a3, 28(sp)
    sw a4, 32(sp)
    sw a5, 36(sp)
    sw a6, 40(sp)
    sw a7, 44(sp)
    addi a3, sp, 28
    call fmt_format
    lw ra, 0(sp)
    addi sp, sp, 48
    ret
