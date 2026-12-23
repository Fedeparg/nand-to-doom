/* Entry point and raw system call for smoke32.c on riscv32 (Linux user ABI). */
    .text
    .globl _start
_start:
    call smoke_main
    li a7, 93
    ecall
    .globl sys3
sys3:                              /* long sys3(long a, long b, long c, long nr) */
    mv a7, a3
    ecall
    ret
