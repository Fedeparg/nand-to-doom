/* First kernel code of pid 1: run init_entry, then enter user mode through the
 * trap frame it prepared. */
    .section .text
    .globl init_trampoline
init_trampoline:
    call init_entry
    j user_return
