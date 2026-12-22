# Linux rv32 user program: write(1, msg, len) then exit(0).
    .section .text
    .globl _start
_start:
    li   a0, 1
    la   a1, msg
    li   a2, 16
    li   a7, 64          # write
    ecall
    li   a0, 0
    li   a7, 93          # exit
    ecall
    .section .rodata
msg:
    .ascii "hello rv32-user\n"
