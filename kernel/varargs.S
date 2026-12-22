/* Variadic front ends without <stdarg.h>: the psABI passes variadic words in
 * a-registers and then on the stack, so spilling the registers right below the
 * incoming stack arguments gives one contiguous array of words. */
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
panic:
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
    mv a2, ra
    addi a3, sp, 48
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
