/* RV32IMA + Zicsr + Zifencei instruction, register and CSR tables. */
#ifndef N2D_BINUTILS_ISA_H
#define N2D_BINUTILS_ISA_H

#include <stdint.h>

enum fmt {
    F_R,      /* rd, rs1, rs2 */
    F_I,      /* rd, rs1, imm */
    F_SHIFT,  /* rd, rs1, shamt */
    F_LOAD,   /* rd, imm(rs1) */
    F_STORE,  /* rs2, imm(rs1) */
    F_BRANCH, /* rs1, rs2, target */
    F_U,      /* rd, imm20 */
    F_JAL,
    F_JALR,
    F_AMO,    /* rd, rs2, (rs1) */
    F_LR,     /* rd, (rs1) */
    F_CSR,    /* rd, csr, rs1 */
    F_CSRI,   /* rd, csr, uimm */
    F_NONE,   /* no operands, fixed encoding */
    F_FENCE,
    F_SFENCE
};

struct insn {
    const char *name;
    int fmt;
    uint32_t match;
};

extern const struct insn insns[];
extern const int ninsns;

const struct insn *find_insn(const char *name);
/* Register number for x0..x31 or an ABI name; -1 if it is not a register. */
int find_reg(const char *name);
extern const char *const reg_names[32];
/* CSR number for a CSR name; -1 if unknown. */
int find_csr(const char *name);
/* CSR name for a number, or NULL. */
const char *csr_name(uint32_t num);

#endif
