/* env/v/vm.c includes this but uses nothing from it. It does contain one F-extension mnemonic,
 * `fssr x0`, whose encoding it uses to recognise FP tests; spell it for an assembler without F. */
__asm__(".macro fssr reg\n csrw 0x003, \\reg\n.endm");
