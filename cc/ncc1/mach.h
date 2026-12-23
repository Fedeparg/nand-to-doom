/* Machine IR of the RV32 back end: one entry per instruction or small pseudo.
 * Registers 0-31 are x0-x31, FIRST_VREG and up are virtual. Shared by isel.c,
 * regalloc.c and emit.c. */
#ifndef MACH_H
#define MACH_H

#include "ncc1.h"

enum { R_ZERO = 0, R_RA = 1, R_SP = 2, R_GP = 3, R_TP = 4, R_T0 = 5, R_T1 = 6, R_T2 = 7, R_S0 = 8,
       R_S1 = 9, R_A0 = 10, R_A7 = 17, R_S2 = 18, R_S11 = 27, R_T3 = 28, R_T5 = 30, R_T6 = 31,
       FIRST_VREG = 32 };

enum mop {
    M_NOP,
    /* rd = rs1 op rs2 */
    M_ADD, M_SUB, M_SLL, M_SLT, M_SLTU, M_XOR, M_SRL, M_SRA, M_OR, M_AND, M_MUL, M_MULHU, M_MULH, M_DIV,
    M_DIVU, M_REM, M_REMU,
    /* rd = rs1 op imm */
    M_ADDI, M_SLTI, M_SLTIU, M_XORI, M_ORI, M_ANDI, M_SLLI, M_SRLI, M_SRAI,
    /* rd = mem */
    M_LB, M_LBU, M_LH, M_LHU, M_LW,
    /* mem = rs2 */
    M_SB, M_SH, M_SW,
    M_LI,                       /* rd = imm */
    M_LUI,                      /* rd = %hi(sym+imm) */
    M_LA,                       /* rd = sym+imm */
    M_MV,                       /* rd = rs1 */
    /* control */
    M_BEQ, M_BNE, M_BLT, M_BGE, M_BLTU, M_BGEU,         /* to block 'target' */
    M_J,
    M_JTAB,                     /* jump through table sw indexed by rs1; clobbers t5 t6 */
    M_CALL,                     /* sym, or rs1; uses the first imm argument registers */
    M_TAIL,                     /* the same as the last thing the function does */
    M_RET,                      /* imm = number of result registers in use */
    M_EBREAK,
    M_NOPS
};

enum mode {                     /* address of loads and stores, second operand of M_ADDI */
    A_IMM,                      /* rs1 + imm */
    A_LO,                       /* rs1 + %lo(sym+imm) */
    A_SYM,                      /* loads only: absolute, rd holds the high part meanwhile */
    A_SLOT,                     /* frame slot 'slot' + imm */
    A_OUT,                      /* outgoing argument area + imm */
    A_IN                        /* incoming argument words, imm bytes from word 0 (a0) */
};

struct mins {
    uint8_t op, mode;
    int16_t slot;
    int32_t rd, rs1, rs2;       /* -1 = none */
    int32_t imm;
    int32_t target;             /* block id */
    union {
        struct symbol *sym;
        struct ir_switch *sw;
    } u;
};

struct mblock {
    int first, end;             /* range in code[] */
    uint32_t freq;              /* estimated executions, 256 = once per call */
    int nsucc;
    int *succ;
    int head;                   /* header of the innermost loop around (not including) this block, */
    int is_head;                /* which may itself be a header */
    int entry;                  /* headers: the block that leads into the loop, or -1 */
};

struct call_save {              /* a caller-saved register kept in memory during a call */
    int call;                   /* instruction */
    int16_t reg, slot;
    uint8_t store;              /* also written here, not only read back */
};

struct mfunc {
    struct ir_func *ir;
    struct mins *code;
    int ncode, capcode;
    struct mblock *blocks;
    int nblocks;
    int nregs;                  /* physical + virtual */
    uint32_t out_size;          /* bytes of outgoing stack arguments */
    int has_calls;              /* ra must be saved */
    int uses_ra;                /* for __builtin_return_address */
    int cheap_return;           /* few registers to restore */
    /* register allocation */
    int16_t *assign;            /* per register number: physical register, or -1 */
    int32_t *spill;             /* frame slot of a spilled register, or -1 */
    int32_t *again;             /* instruction that recomputes a register at every use, or -1 */
    int32_t *copy;              /* slot that receives a copy whenever the register is written, or -1 */
    struct call_save *saves;    /* ordered by call */
    int nsaves;
    uint32_t used_saved;        /* callee-saved registers in use */
};

void isel(struct mfunc *m, struct ir_func *f);          /* isel.c */
void regalloc(struct mfunc *m);                         /* regalloc.c */
void postpass(struct mfunc *m);                         /* post.c */
void emit_function(struct mfunc *m, struct buf *out);   /* emit.c */

#endif
