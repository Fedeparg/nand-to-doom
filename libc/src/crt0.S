/* Process entry (SOFTWARE.md section 4): sp points at argc, followed by argv[],
   NULL, envp[], NULL. */
    .text
    .align 2
    .globl _start
    .type _start, @function
_start:
    li fp, 0
    li ra, 0
    lw a0, 0(sp)            /* argc */
    addi a1, sp, 4          /* argv */
    slli a2, a0, 2
    add a2, a2, a1
    addi a2, a2, 4          /* envp */
    andi sp, sp, -16
    call __libc_start
1:
    j 1b
    .size _start, . - _start
