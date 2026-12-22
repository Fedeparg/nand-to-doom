# Endless mixed work for speed measurements: loads, stores, ALU, a call per iteration.
#include <n2d/defs.h>
    .section .text
    .globl _start
_start:
    li      sp, N2D_RAM_BASE + 0x100000
    li      s0, N2D_RAM_BASE + 0x200000
    li      s1, 0
1:  li      t0, 0xffff
    and     t0, t0, s1
    andi    t0, t0, -4
    add     a0, s0, t0
    call    mix
    addi    s1, s1, 68
    j       1b
mix:
    addi    sp, sp, -16
    sw      ra, 12(sp)
    li      t1, 8
2:  lw      t0, 0(a0)
    add     t0, t0, s1
    slli    t2, t0, 3
    xor     t0, t0, t2
    sw      t0, 0(a0)
    addi    a0, a0, 4
    addi    t1, t1, -1
    bnez    t1, 2b
    lw      ra, 12(sp)
    addi    sp, sp, 16
    ret
