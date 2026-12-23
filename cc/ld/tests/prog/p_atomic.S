# Hand-written code: atomics, pc-relative operators, numeric labels, data expressions.
#define ITER 50
.equ STEP, 3
.text
.globl main
.type main, @function
main:
    addi sp, sp, -16
    sw ra, 12(sp)
    la a0, counter
    li t0, ITER
1:  li t1, STEP
    amoadd.w.aqrl zero, t1, (a0)
2:  lr.w t2, (a0)
    addi t2, t2, 1
    sc.w t3, t2, (a0)
    bnez t3, 2b
    addi t0, t0, -1
    bgtz t0, 1b
3:  auipc a1, %pcrel_hi(msg)
    addi a1, a1, %pcrel_lo(3b)
    li a0, 1
    lw a2, msglen
    call sys_write
    lui a3, %hi(table)
    lw a4, %lo(table+8)(a3)     /* third entry: end - start */
    lw a5, counter
    add a0, a4, a5
    sw a0, result, t0
    lw a0, result
    andi a0, a0, 0xff
    lw ra, 12(sp)
    addi sp, sp, 16
    ret
.size main, .-main

.section .rodata
msg:    .ascii "atomics\n"
.Lend:
msglen: .word .Lend - msg
.balign 4
table:  .word main, msg, .Lend - msg, table + 4

.data
counter: .word 5
.bss
.align 2
result: .zero 4
