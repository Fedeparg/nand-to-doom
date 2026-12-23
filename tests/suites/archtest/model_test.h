/* riscv-arch-test target header for the N2D machine (docs/contracts/MACHINE.md) and the
 * reference model. A test ends by writing 1 to `tohost`; nothing is printed. The signature is
 * the memory between begin_signature and end_signature. */
#ifndef N2D_MODEL_TEST_H
#define N2D_MODEL_TEST_H

#define RVMODEL_BOOT

#define RVMODEL_HALT                                  \
    li x1, 1;                                         \
    la x2, tohost;                                    \
    n2d_halt: sw x1, 0(x2);                           \
    j n2d_halt;

#define RVMODEL_DATA_BEGIN                            \
    .pushsection .tohost, "aw", @progbits;            \
    .align 6; .global tohost; tohost: .dword 0;       \
    .align 6; .global fromhost; fromhost: .dword 0;   \
    .popsection;                                      \
    .align 4; .global begin_signature; begin_signature:

#define RVMODEL_DATA_END                              \
    .align 4; .global end_signature; end_signature:

#define RVMODEL_IO_INIT
#define RVMODEL_IO_WRITE_STR(_R, _STR)
#define RVMODEL_IO_CHECK()
#define RVMODEL_IO_ASSERT_GPR_EQ(_S, _R, _I)
#define RVMODEL_IO_ASSERT_SFPR_EQ(_F, _R, _I)
#define RVMODEL_IO_ASSERT_DFPR_EQ(_D, _R, _I)

/* No test of this subset raises interrupts. */
#define RVMODEL_SET_MSW_INT
#define RVMODEL_CLEAR_MSW_INT
#define RVMODEL_CLEAR_MTIMER_INT
#define RVMODEL_CLEAR_MEXT_INT

#endif
