# M-mode bare metal for QEMU "virt": print on the ns16550 at 0x10000000, touch
# stimecmp (Sstc; traps to fail if the extension is absent), then power off
# through sifive_test at 0x100000.
    .section .text.init
    .globl _start
_start:
    la   t0, fail
    csrw mtvec, t0
    li   t0, 0x10000000
    la   t1, msg
1:  lbu  t2, 0(t1)
    beqz t2, 2f
    sb   t2, 0(t0)
    addi t1, t1, 1
    j    1b
2:  csrw 0x14d, zero     # stimecmp
    li   t0, 0x100000
    li   t1, 0x5555      # pass: QEMU exits 0
    sw   t1, 0(t0)
3:  j    3b
    .balign 4
fail:
    li   t0, 0x100000
    li   t1, 0x13333     # fail with code 1
    sw   t1, 0(t0)
4:  j    4b
    .section .rodata
msg:
    .asciz "hello rv32-virt\n"
