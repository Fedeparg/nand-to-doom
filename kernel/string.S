/* Memory primitives. In assembly so that no compiler can turn the loop inside
 * memcpy into a call to memcpy. Compilers may call these implicitly. */
    .section .text

    .globl memmove
memmove:
    bgeu a1, a0, memcpy             /* src >= dst: forward copy is safe */
    add t0, a1, a2
    bgeu a0, t0, memcpy             /* no overlap */
    add a3, a0, a2                  /* copy backwards */
    add a1, a1, a2
    or t0, a3, a1
    andi t0, t0, 3
    bnez t0, 3f
    li t5, 4
2:  bltu a2, t5, 3f
    lw t0, -4(a1)
    sw t0, -4(a3)
    addi a1, a1, -4
    addi a3, a3, -4
    addi a2, a2, -4
    j 2b
3:  beqz a2, 4f
    lbu t0, -1(a1)
    sb t0, -1(a3)
    addi a1, a1, -1
    addi a3, a3, -1
    addi a2, a2, -1
    j 3b
4:  ret

    .globl memcpy
memcpy:
    mv a3, a0
    or t0, a0, a1
    andi t0, t0, 3
    bnez t0, 3f
    li t5, 32
1:  bltu a2, t5, 2f
    lw t0, 0(a1)
    lw t1, 4(a1)
    lw t2, 8(a1)
    lw t3, 12(a1)
    sw t0, 0(a3)
    sw t1, 4(a3)
    sw t2, 8(a3)
    sw t3, 12(a3)
    lw t0, 16(a1)
    lw t1, 20(a1)
    lw t2, 24(a1)
    lw t3, 28(a1)
    sw t0, 16(a3)
    sw t1, 20(a3)
    sw t2, 24(a3)
    sw t3, 28(a3)
    addi a1, a1, 32
    addi a3, a3, 32
    addi a2, a2, -32
    j 1b
2:  li t5, 4
    bltu a2, t5, 3f
    lw t0, 0(a1)
    sw t0, 0(a3)
    addi a1, a1, 4
    addi a3, a3, 4
    addi a2, a2, -4
    j 2b
3:  beqz a2, 4f
    lbu t0, 0(a1)
    sb t0, 0(a3)
    addi a1, a1, 1
    addi a3, a3, 1
    addi a2, a2, -1
    j 3b
4:  ret

    .globl memset
memset:
    mv a3, a0
    andi a1, a1, 255
1:  andi t0, a3, 3                  /* align */
    beqz t0, 2f
    beqz a2, 5f
    sb a1, 0(a3)
    addi a3, a3, 1
    addi a2, a2, -1
    j 1b
2:  slli t0, a1, 8
    or a1, a1, t0
    slli t0, a1, 16
    or a1, a1, t0
    li t5, 64
3:  bltu a2, t5, 4f
    sw a1, 0(a3)
    sw a1, 4(a3)
    sw a1, 8(a3)
    sw a1, 12(a3)
    sw a1, 16(a3)
    sw a1, 20(a3)
    sw a1, 24(a3)
    sw a1, 28(a3)
    sw a1, 32(a3)
    sw a1, 36(a3)
    sw a1, 40(a3)
    sw a1, 44(a3)
    sw a1, 48(a3)
    sw a1, 52(a3)
    sw a1, 56(a3)
    sw a1, 60(a3)
    addi a3, a3, 64
    addi a2, a2, -64
    j 3b
4:  li t5, 4
    bltu a2, t5, 6f
    sw a1, 0(a3)
    addi a3, a3, 4
    addi a2, a2, -4
    j 4b
6:  beqz a2, 5f
    sb a1, 0(a3)
    addi a3, a3, 1
    addi a2, a2, -1
    j 6b
5:  ret

    .globl memcmp
memcmp:
1:  beqz a2, 2f
    lbu t0, 0(a0)
    lbu t1, 0(a1)
    bne t0, t1, 3f
    addi a0, a0, 1
    addi a1, a1, 1
    addi a2, a2, -1
    j 1b
2:  li a0, 0
    ret
3:  sub a0, t0, t1
    ret
