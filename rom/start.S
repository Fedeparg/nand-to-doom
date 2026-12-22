/* Boot ROM entry (docs/contracts/MACHINE.md section 5). Reset state: M mode,
 * pc = N2D_ROM_BASE, everything else zero. The ROM has no writable data; the
 * stack is at the end of RAM. */
#include <n2d/defs.h>

    .section .text
    .globl _start
_start:
    la t0, rom_trap
    csrw mtvec, t0
    li t0, N2D_SYSINFO_BASE
    lw t0, N2D_SYSINFO_RAM_SIZE(t0)
    li sp, N2D_RAM_BASE
    add sp, sp, t0
    call rom_load               /* returns the address to start at */
    fence.i                     /* mtvec stays: if there is nothing to run, fail */
    mv t0, a0
    li a0, 0
    li a1, 0
    jr t0

/* Any exception while loading, or before the loaded program installs its own
 * handler, is fatal: finish with code 2. */
    .balign 4
rom_trap:
    li t0, N2D_TEST_BASE
    li t1, (N2D_TEST_FAIL | (2 << 16))
    sw t1, 0(t0)
1:  j 1b
