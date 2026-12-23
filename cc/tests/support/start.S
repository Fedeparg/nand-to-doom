# Program entry, system calls and setjmp for the compiler tests (Linux rv32 ABI).
    .text
    .globl _start
_start:
    lw a0, 0(sp)
    addi a1, sp, 4
    slli a2, a0, 2
    add a2, a2, a1
    addi a2, a2, 4
    andi sp, sp, -16
    call main
    call exit
    .globl _exit
_exit:
    li a7, 94
    ecall
1:  j 1b
    .globl sys_call
sys_call:
    mv a7, a0
    mv a0, a1
    mv a1, a2
    mv a2, a3
    mv a3, a4
    ecall
    ret
    .globl setjmp
    .globl _setjmp
setjmp:
_setjmp:
    sw ra, 0(a0)
    sw sp, 4(a0)
    sw s0, 8(a0)
    sw s1, 12(a0)
    sw s2, 16(a0)
    sw s3, 20(a0)
    sw s4, 24(a0)
    sw s5, 28(a0)
    sw s6, 32(a0)
    sw s7, 36(a0)
    sw s8, 40(a0)
    sw s9, 44(a0)
    sw s10, 48(a0)
    sw s11, 52(a0)
    li a0, 0
    ret
    .globl longjmp
    .globl _longjmp
longjmp:
_longjmp:
    lw ra, 0(a0)
    lw sp, 4(a0)
    lw s0, 8(a0)
    lw s1, 12(a0)
    lw s2, 16(a0)
    lw s3, 20(a0)
    lw s4, 24(a0)
    lw s5, 28(a0)
    lw s6, 32(a0)
    lw s7, 36(a0)
    lw s8, 40(a0)
    lw s9, 44(a0)
    lw s10, 48(a0)
    lw s11, 52(a0)
    mv a0, a1
    bnez a0, 1f
    li a0, 1
1:  ret
