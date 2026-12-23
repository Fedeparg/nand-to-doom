/* Process entry and the one system call of the smoke test (Linux rv32 ABI,
 * for qemu-riscv32 user mode). */
        .text
        .globl  _start
_start:
        call    main
        li      a7, 93          /* exit */
        ecall

        .globl  sys_write
sys_write:
        li      a7, 64          /* write */
        ecall
        ret
