# Self-modifying code and changes of translation, each followed by the fence the spec asks for.
#include "layout.h"
#define LEAFX(pa) ((pa) >> 2 | 0xcf)
.globl program, ptes
.text
.macro PUT reg                      # append a register to the log
    lw   x28, 128(x31)
    sw   \reg, 0(x28)
    addi x28, x28, 4
    sw   x28, 128(x31)
.endm

program:
    # A function rewritten in place 100 times, called after fence.i each time.
    li   s0, EXEC
    li   s1, 0x00000513             # addi a0, zero, imm
    li   s2, 0
1:  slli t0, s2, 20
    or   t0, t0, s1
    sw   t0, 0(s0)
    fence.i
    jalr ra, 0(s0)
    PUT  a0
    addi s2, s2, 1
    li   t1, 100
    bne  s2, t1, 1b

    # The same through byte and halfword stores, and an AMO.
    li   t0, 0x7f
    sb   t0, 3(s0)
    fence.i
    jalr ra, 0(s0)
    PUT  a0
    li   t0, 0x1230
    sh   t0, 2(s0)
    fence.i
    jalr ra, 0(s0)
    PUT  a0
    li   t0, 0x00100000
    amoadd.w x0, t0, (s0)
    fence.i
    jalr ra, 0(s0)
    PUT  a0
1:  lr.w t1, (s0)
    add  t1, t1, t0
    sc.w t2, t1, (s0)
    bnez t2, 1b
    fence.i
    jalr ra, 0(s0)
    PUT  a0

    # S mode with paging: code written through another mapping of its page.
    csrw satp, zero
    la   t0, m_trap
    csrw mtvec, t0
    li   t0, 1<<31 | ROOT>>12
    csrw satp, t0
    sfence.vma
    li   t0, 1<<11
    csrw mstatus, t0
    la   t0, supervisor
    csrw mepc, t0
    mret
supervisor:
    li   s0, 0x40000000             # -> EXEC
    li   s3, 0x40001000             # -> EXEC too
    li   s2, 0
2:  slli t0, s2, 20
    or   t0, t0, s1
    sw   t0, 0(s3)
    fence.i
    jalr ra, 0(s0)
    PUT  a0
    addi s2, s2, 1
    li   t1, 40
    bne  s2, t1, 2b

    # The page under one address changes from one function to another.
    li   s4, TABA
    li   s5, LEAFX(EXEC)
    li   s6, LEAFX(EXEC+0x1000)
    li   t1, 0x00a00513
    li   t2, EXEC+0x1000
    sw   t1, 0(t2)
    fence.i
    li   s2, 10
3:  sw   s6, 0(s4)
    sfence.vma s0, zero
    jalr ra, 0(s0)
    PUT  a0
    lw   a1, 0(s0)
    PUT  a1
    sw   s5, 0(s4)
    sfence.vma
    jalr ra, 0(s0)
    PUT  a0
    lw   a1, 0(s0)
    PUT  a1
    addi s2, s2, -1
    bnez s2, 3b

    # Two address spaces that differ in the page at 0x40000000.
    li   s5, 1<<31 | ROOT>>12
    li   s6, 1<<31 | (ROOT+0x4000)>>12
    li   s2, 10
4:  csrw satp, s6
    sfence.vma
    jalr ra, 0(s0)
    PUT  a0
    sw   s2, 0x100(s0)
    csrw satp, s5
    sfence.vma
    jalr ra, 0(s0)
    PUT  a0
    lw   a1, 0x100(s0)
    PUT  a1
    addi s2, s2, -1
    bnez s2, 4b

    # Execution runs off a page into the next one, which is mapped elsewhere, then into a hole.
    li   t0, EXEC+0xffc
    sw   s1, 0(t0)
    li   t0, EXEC+0x1000
    li   t1, 0x00150513             # addi a0, a0, 1
    sw   t1, 0(t0)
    li   t2, 0x00008067
    sw   t2, 4(t0)
    fence.i
    li   t0, 0x40004ffc
    jalr ra, 0(t0)
    PUT  a0
    li   t0, 0x40006ffc             # next page not executable: tval is its address
    jalr ra, 0(t0)
    PUT  a0
    li   t0, 0x40008ffc             # next page not mapped
    jalr ra, 0(t0)
    PUT  a0
    li   x27, 0x5a
    la   t0, blocks
    sw   t0, 136(x31)
    ecall

.balign 4
blocks: .word finish
ptes:
    .word ROOT+0x800, LEAFX(0x80000000), ROOT+0x400, TABA>>2|1
    .word ROOT+0x4800, LEAFX(0x80000000), ROOT+0x4400, TABB>>2|1
    .word TABA, LEAFX(EXEC), TABA+4, LEAFX(EXEC)
    .word TABA+16, LEAFX(EXEC), TABA+20, LEAFX(EXEC+0x1000)
    .word TABA+24, LEAFX(EXEC), TABA+28, EXEC>>2|0xc7, TABA+32, LEAFX(EXEC)
    .word TABB, LEAFX(EXEC+0x1000)
    .word 0, 0
