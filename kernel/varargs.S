/* Variadic front ends without <stdarg.h>: the psABI passes variadic words in
 * a-registers and then on the stack, so spilling the registers right below the
 * incoming stack arguments gives one contiguous array of words. */
#include "layout.h"
    .section .text

    .globl kprintf                  /* void kprintf(const char *fmt, ...) */
kprintf:
    addi sp, sp, -48
    sw ra, 0(sp)
    sw a1, 20(sp)
    sw a2, 24(sp)
    sw a3, 28(sp)
    sw a4, 32(sp)
    sw a5, 36(sp)
    sw a6, 40(sp)
    sw a7, 44(sp)
    addi a1, sp, 20
    call kvprintf
    lw ra, 0(sp)
    addi sp, sp, 48
    ret

    .globl panic                    /* void panic(const char *fmt, ...) */
panic:                              /* 0: struct trapframe, then room for a1-a7 */
    addi sp, sp, -(TF_SIZE + 48)
    sw x1, 4(sp)
    sw x3, 12(sp)
    sw x4, 16(sp)
    sw x5, 20(sp)
    sw x6, 24(sp)
    sw x7, 28(sp)
    sw x8, 32(sp)
    sw x9, 36(sp)
    sw x10, 40(sp)
    sw x11, 44(sp)
    sw x12, 48(sp)
    sw x13, 52(sp)
    sw x14, 56(sp)
    sw x15, 60(sp)
    sw x16, 64(sp)
    sw x17, 68(sp)
    sw x18, 72(sp)
    sw x19, 76(sp)
    sw x20, 80(sp)
    sw x21, 84(sp)
    sw x22, 88(sp)
    sw x23, 92(sp)
    sw x24, 96(sp)
    sw x25, 100(sp)
    sw x26, 104(sp)
    sw x27, 108(sp)
    sw x28, 112(sp)
    sw x29, 116(sp)
    sw x30, 120(sp)
    sw x31, 124(sp)
    addi t0, sp, TF_SIZE + 48
    sw t0, 8(sp)
    sw ra, TF_EPC(sp)
    sw a1, (TF_SIZE + 20)(sp)
    sw a2, (TF_SIZE + 24)(sp)
    sw a3, (TF_SIZE + 28)(sp)
    sw a4, (TF_SIZE + 32)(sp)
    sw a5, (TF_SIZE + 36)(sp)
    sw a6, (TF_SIZE + 40)(sp)
    sw a7, (TF_SIZE + 44)(sp)
    addi a1, sp, TF_SIZE + 20
    mv a2, sp
    call vpanic
1:  j 1b

    .globl ksnprintf                /* int ksnprintf(char *buf, u32 size, const char *fmt, ...) */
ksnprintf:
    addi sp, sp, -48
    sw ra, 0(sp)
    sw a3, 28(sp)
    sw a4, 32(sp)
    sw a5, 36(sp)
    sw a6, 40(sp)
    sw a7, 44(sp)
    addi a3, sp, 28
    call fmt_format
    lw ra, 0(sp)
    addi sp, sp, 48
    ret
