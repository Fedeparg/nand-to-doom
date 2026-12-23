# M-mode bare metal: print a line on the UART, take an ecall and an ebreak through the trap vector,
# check what the CSRs say, stop through the test finisher. Also runs on qemu-system-riscv32 -M virt.
    .section .text.init
    .globl _start
_start:
    la   t0, trap
    csrw mtvec, t0
    li   s0, 0x10000000
    la   a0, msg
    call puts
    li   s1, 0
    ecall
1:  ebreak
2:  li   t0, 11 * 16 + 3        # causes seen, in order
    li   a0, 1
    bne  s1, t0, fail
    csrr t0, mscratch
    la   t1, 2b
    li   a0, 2
    bne  t0, t1, fail
    la   a0, ok
    call puts
    li   t0, 0x100000
    li   t1, 0x5555
    sw   t1, 0(t0)
3:  j    3b

fail:                           # a0 = code
    slli a0, a0, 16
    li   t1, 0x3333
    or   a0, a0, t1
    li   t0, 0x100000
    sw   a0, 0(t0)
4:  j    4b

puts:
    lbu  t0, 0(a0)
    beqz t0, 6f
5:  lbu  t1, 5(s0)
    andi t1, t1, 0x20
    beqz t1, 5b
    sb   t0, 0(s0)
    addi a0, a0, 1
    j    puts
6:  ret

    .balign 4
trap:
    csrr t2, mcause
    slli s1, s1, 4
    or   s1, s1, t2
    csrr t2, mepc
    addi t2, t2, 4
    csrw mepc, t2
    csrw mscratch, t2
    mret

    .section .rodata
msg: .asciz "hello from the N2D chip\n"
ok:  .asciz "traps ok\n"
