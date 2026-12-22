/* The only code that touches user virtual addresses.
 *
 * All functions here are leaves that never move sp, so a fault that cannot be
 * resolved is handled by continuing at uaccess_fault, which returns -EFAULT
 * straight to the C caller. The caller has already checked the address range.
 * SUM is set only while inside. */
#include "layout.h"
#include <n2d/abi.h>

    .section .text
    .globl uaccess_begin
uaccess_begin:

    .globl ucopy_raw                /* int ucopy_raw(void *dst, const void *src, u32 n) */
ucopy_raw:
    li t6, SSTATUS_SUM
    csrs sstatus, t6
    or t0, a0, a1
    andi t0, t0, 3
    bnez t0, 3f
    li t5, 16
1:  bltu a2, t5, 2f
    lw t0, 0(a1)
    lw t1, 4(a1)
    lw t2, 8(a1)
    lw t3, 12(a1)
    sw t0, 0(a0)
    sw t1, 4(a0)
    sw t2, 8(a0)
    sw t3, 12(a0)
    addi a0, a0, 16
    addi a1, a1, 16
    addi a2, a2, -16
    j 1b
2:  li t5, 4
    bltu a2, t5, 3f
    lw t0, 0(a1)
    sw t0, 0(a0)
    addi a0, a0, 4
    addi a1, a1, 4
    addi a2, a2, -4
    j 2b
3:  beqz a2, 4f
    lbu t0, 0(a1)
    sb t0, 0(a0)
    addi a0, a0, 1
    addi a1, a1, 1
    addi a2, a2, -1
    j 3b
4:  csrc sstatus, t6
    li a0, 0
    ret

    .globl uzero_raw                /* int uzero_raw(void *dst, u32 n) */
uzero_raw:
    li t6, SSTATUS_SUM
    csrs sstatus, t6
1:  beqz a1, 2f
    sb zero, 0(a0)
    addi a0, a0, 1
    addi a1, a1, -1
    j 1b
2:  csrc sstatus, t6
    li a0, 0
    ret

/* int ustr_raw(char *dst, const char *src, u32 max): length without the NUL,
 * or max if there is no NUL in the first max bytes. */
    .globl ustr_raw
ustr_raw:
    li t6, SSTATUS_SUM
    csrs sstatus, t6
    li t1, 0
1:  beq t1, a2, 2f
    lbu t0, 0(a1)
    sb t0, 0(a0)
    beqz t0, 2f
    addi a0, a0, 1
    addi a1, a1, 1
    addi t1, t1, 1
    j 1b
2:  csrc sstatus, t6
    mv a0, t1
    ret

    .globl uaccess_end
uaccess_end:

    .globl uaccess_fault
uaccess_fault:
    li t6, SSTATUS_SUM
    csrc sstatus, t6
    li a0, -N2D_EFAULT
    ret
