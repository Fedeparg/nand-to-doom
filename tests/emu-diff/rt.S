# Runtime of the random programs: trap handlers that record what happened, block switching and the
# final report. Everything the program learns goes to the UART as hex words, so that the outputs of
# two machines can be compared byte by byte.
#
# Reserved registers: x25 x26 temporaries of generated sequences, x27 end-of-block mark,
# x28 temporary of m_trap, x29 = mstatus.MPRV, x30 scratch data, x31 = ctx.
#include "layout.h"
#define MARK 0x5a

.section .text.init
.globl _start
_start:
    la   t0, m_trap
    csrw mtvec, t0
    li   t0, 0x02004000         # no timer interrupt from mtimecmp
    li   t1, -1
    sw   t1, 0(t0)
    sw   t1, 4(t0)
    csrw 0x14d, t1
    csrw 0x15d, t1
    li   x31, CTX
    li   x29, 1<<17
    li   x27, 0
    li   t0, LOG
    sw   t0, 128(x31)
    li   t0, EXEC               # pages full of `jalr x0, 0(x1)`
    li   t1, EXEC+0x2000
    li   t2, 0x00008067
1:  sw   t2, 0(t0)
    addi t0, t0, 4
    bltu t0, t1, 1b
    li   t0, ROOT               # tables: (address, value) pairs
    la   t1, ptes
2:  lw   t2, 0(t1)
    lw   t3, 4(t1)
    addi t1, t1, 8
    beqz t2, 3f
    sw   t3, 0(t2)
    j    2b
3:  .irp r,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15   # QEMU's boot code leaves values behind
    li   x\r, 0
    .endr
    j    program

.macro SAVE base
    .irp r,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
    sw   x\r, (\base+4*\r)(x31)
    .endr
.endm
.macro RESTORE base
    .irp r,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
    lw   x\r, (\base+4*\r)(x31)
    .endr
.endm
.macro REGSUM base                  # x5 = checksum of the saved registers
    li   x5, 0
    .irp r,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
    lw   x6, (\base+4*\r)(x31)
    slli x7, x5, 5
    sub  x5, x7, x5
    add  x5, x5, x6
    .endr
.endm

.balign 256
.globl m_trap
m_trap:                             # direct mode, or vectored with all vectors jumping here
    .rept 12
    j    m_common
    .endr
m_common:
    csrrc x28, mstatus, x29         # MPRV off; the old value is restored on exit
    sw   x28, 132(x31)
    SAVE 0
    csrr x10, mcause
    csrr x11, mepc
    csrr x12, mtval
    csrr x13, mip
    andi x13, x13, 0x222
    li   x9, 0x3d000003             # record tag: M
    REGSUM 0
    lw   x8, 128(x31)
    sw   x9, 0(x8)
    sw   x10, 4(x8)
    sw   x11, 8(x8)
    sw   x12, 12(x8)
    sw   x13, 16(x8)
    sw   x28, 20(x8)
    sw   x5, 24(x8)
    addi x8, x8, 28
    sw   x8, 128(x31)
    bltz x10, m_int
    addi x5, x10, -8                # ecall with the mark: next block
    li   x6, 4
    bgeu x5, x6, 1f
    li   x6, MARK
    bne  x27, x6, 1f
    li   x27, 0
    lw   x5, 136(x31)
    addi x6, x5, 4
    sw   x6, 136(x31)
    lw   x5, 0(x5)
    csrw mepc, x5
    li   x5, 3<<11
    csrw mstatus, x5                # back to M, interrupts off
    RESTORE 0
    mret
1:  li   x6, 1                      # failed fetch: the jump left its return address in x1
    beq  x10, x6, 2f
    li   x6, 12
    beq  x10, x6, 2f
    addi x11, x11, 4
    j    3f
2:  lw   x11, 4(x31)
3:  csrw mepc, x11
    j    m_exit
m_int:                              # every interrupt is taken once per block
    li   x5, 1
    sll  x5, x5, x10
    csrc mie, x5
m_exit:
    RESTORE 0
    lw   x28, 132(x31)
    csrw mstatus, x28
    mret

.balign 256
.globl s_trap
s_trap:
    .rept 12
    j    s_common
    .endr
s_common:
    SAVE 64
    csrr x10, scause
    csrr x11, sepc
    csrr x12, stval
    csrr x13, sip
    csrr x14, sstatus
    li   x9, 0x3d000001
    REGSUM 64
    lw   x8, 128(x31)
    sw   x9, 0(x8)
    sw   x10, 4(x8)
    sw   x11, 8(x8)
    sw   x12, 12(x8)
    sw   x13, 16(x8)
    sw   x14, 20(x8)
    sw   x5, 24(x8)
    addi x8, x8, 28
    sw   x8, 128(x31)
    bltz x10, s_int
    li   x6, 8
    bne  x10, x6, 1f
    li   x6, MARK
    bne  x27, x6, 1f
    RESTORE 64
    ecall                           # does not return
1:  li   x6, 1
    beq  x10, x6, 2f
    li   x6, 12
    beq  x10, x6, 2f
    addi x11, x11, 4
    j    3f
2:  lw   x11, 68(x31)
3:  csrw sepc, x11
    j    s_exit
s_int:
    li   x5, 1
    sll  x5, x5, x10
    csrc sie, x5
s_exit:
    RESTORE 64
    sret

.globl finish
finish:                             # print the log, the data pages and halt
    csrw mstatus, zero
    la   t0, m_trap
    csrw mtvec, t0
    li   s0, LOG
    lw   s1, 128(x31)
    call dump
    li   s0, DATA
    li   s1, DATA+0x8000
    li   s2, 0
1:  lw   t0, 0(s0)
    slli t1, s2, 5
    sub  s2, t1, s2
    add  s2, s2, t0
    addi s0, s0, 4
    andi t0, s0, 0xff
    bnez t0, 1b
    sw   s2, 140(x31)
    mv   s3, s0
    addi s0, x31, 140
    mv   s4, s1
    addi s1, x31, 144
    call dump
    mv   s0, s3
    mv   s1, s4
    bltu s0, s1, 1b
    li   t0, 0x100000
    li   t1, 0x5555
    sw   t1, 0(t0)
    j    .

.globl dump
dump:                               # words from s0 to s1; a newline before each record tag
    li   t0, 0x10000000
1:  bgeu s0, s1, 5f
    lw   t1, 0(s0)
    addi s0, s0, 4
    srli t2, t1, 8
    li   t3, 0x3d0000
    li   t4, '\n'
    beq  t2, t3, 2f
    li   t4, ' '
2:  sb   t4, 0(t0)
    li   t2, 28
3:  srl  t3, t1, t2
    andi t3, t3, 15
    addi t3, t3, '0'
    li   t4, '9'
    bgeu t4, t3, 4f
    addi t3, t3, 39
4:  sb   t3, 0(t0)
    addi t2, t2, -4
    bgez t2, 3b
    j    1b
5:  ret
