# Bare-metal hello for qemu-system-riscv32 -M virt, linked at the RAM base.
.section .text.init,"ax",@progbits
.globl _start
_start:
    la sp, stack_top
    la a0, msg
    li a1, 0x10000000
1:  lbu a2, 0(a0)
    beqz a2, 2f
    sb a2, 0(a1)
    addi a0, a0, 1
    j 1b
2:  la a0, __bss_start
    la a1, _end
    bgeu a0, a1, fail
    li a0, 0x100000
    li a1, 0x5555
    sw a1, 0(a0)
3:  wfi
    j 3b
fail:
    li a0, 0x100000
    li a1, 0x13333
    sw a1, 0(a0)
    j 3b
.section .rodata
msg: .asciz "virt ok\n"
.bss
.align 4
    .zero 256
stack_top:
