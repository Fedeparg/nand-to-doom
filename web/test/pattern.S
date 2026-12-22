# Bare-metal test guest for the web page: prints to the UART, draws a pattern, then echoes input
# events ("ev XXXXXXXX") and typed characters ("ch XX") until it receives a 'q', and halts.
# Pixel (x, y) of the 320x200 pattern is x << 16 | y << 8 | (x ^ y), each part cut to 8 bits.
#include <n2d/defs.h>

    .section .text
    .globl _start
_start:
    la      sp, stack_top
    la      a0, hello
    call    puts

    li      s0, N2D_FB_BASE
    li      t0, 320
    sw      t0, N2D_FB_WIDTH(s0)
    li      t0, 200
    sw      t0, N2D_FB_HEIGHT(s0)
    li      a0, N2D_FBMEM_BASE
    li      a2, 0                   # y
1:  li      a1, 0                   # x
2:  andi    t0, a1, 0xff
    slli    t0, t0, 16
    slli    t1, a2, 8
    or      t0, t0, t1
    xor     t1, a1, a2
    andi    t1, t1, 0xff
    or      t0, t0, t1
    sw      t0, 0(a0)
    addi    a0, a0, 4
    addi    a1, a1, 1
    li      t0, 320
    bne     a1, t0, 2b
    addi    a2, a2, 1
    li      t0, 200
    bne     a2, t0, 1b
    sw      x0, N2D_FB_PRESENT(s0)
    la      a0, ready
    call    puts

    li      s1, N2D_INPUT_BASE
    li      s2, N2D_UART_BASE
    li      s3, N2D_CLINT_MTIMECMP
    sw      x0, 4(s3)
    li      t0, 1 << 7
    csrw    mie, t0
main_loop:                          # wake up every 50000 ticks and poll
    csrr    t0, time
    li      t1, 50000
    add     t0, t0, t1
    sw      t0, 0(s3)
    wfi
events:
    lw      t0, N2D_INPUT_COUNT(s1)
    beqz    t0, chars
    la      a0, ev
    call    puts
    lw      a0, N2D_INPUT_POP(s1)
    li      a1, 28
    call    puthex
    j       events
chars:
    lbu     t0, 5(s2)
    andi    t0, t0, 1
    beqz    t0, main_loop
    lbu     s4, 0(s2)
    li      t0, 'q'
    beq     s4, t0, quit
    la      a0, ch
    call    puts
    mv      a0, s4
    li      a1, 4
    call    puthex
    j       chars
quit:
    la      a0, bye
    call    puts
    li      t0, N2D_TEST_BASE
    li      t1, N2D_TEST_PASS
    sw      t1, 0(t0)
3:  j       3b

# a0 = string
puts:
    li      t1, N2D_UART_BASE
1:  lbu     t0, 0(a0)
    beqz    t0, 2f
    sb      t0, 0(t1)
    addi    a0, a0, 1
    j       1b
2:  ret

# a0 = value, a1 = bit position of the first digit; ends the line
puthex:
    li      t1, N2D_UART_BASE
1:  srl     t0, a0, a1
    andi    t0, t0, 15
    addi    t0, t0, '0'
    li      t2, '9'
    ble     t0, t2, 2f
    addi    t0, t0, 'a' - '9' - 1
2:  sb      t0, 0(t1)
    addi    a1, a1, -4
    bgez    a1, 1b
    li      t0, '\n'
    sb      t0, 0(t1)
    ret

    .section .rodata
hello: .asciz "hello from the guest\n"
ready: .asciz "pattern drawn\n"
ev:    .asciz "ev "
ch:    .asciz "ch "
bye:   .asciz "bye\n"
    .bss
    .align 4
    .space 1024
stack_top:
