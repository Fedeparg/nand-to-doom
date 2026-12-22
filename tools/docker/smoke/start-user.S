# Startup for picolibc programs run under qemu-riscv32 (user mode). picolibc's
# own crt0 moves sp to the top of its "RAM" region, which is unmapped there, so
# keep the stack QEMU provides. Output goes through semihosting.
    .section .init
    .globl _start
_start:
    .option push
    .option norelax
    la   gp, __global_pointer$
    .option pop
    la   tp, __tls_base
    call __libc_init_array
    li   a0, 0
    li   a1, 0
    call main
    call exit
