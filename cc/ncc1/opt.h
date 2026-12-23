/* Optimiser internals, shared by opt*.c. The IR and its rules: cc/docs/IR.md.
 *
 * Passes run twice: on the IR as generated (irmem = &perm, the result waits for
 * code generation) and after legalisation (irmem = &bemem). Scratch memory
 * comes from tmpmem, which the driver resets after every pass. */
#ifndef OPT_H
#define OPT_H

#include "ncc1.h"

extern struct arena *irmem;     /* where new instructions and blocks go */
enum { DID_GRAPH = 1, DID_SPLIT = 2, DID_LOOPS = 4, DID_STORES = 8 };
extern int opt_did;             /* set by passes that make it worth running others again */
extern int opt_lowered;         /* the function being optimised is legalised */

/* ---- optcfg.c: control flow ------------------------------------------- */

struct loop {
    struct block *header;
    struct loop *parent;
    struct loop *next;          /* all loops, inner ones before outer ones */
    int depth;                  /* 1 = outermost */
    int nblocks;
};

struct cfg {
    struct block **rpo;         /* reachable blocks in reverse postorder */
    int n;
    struct loop *loops;
    int irreducible;
};
extern struct cfg cfg;          /* of the function analysed last; lives in tmpmem */

void cfg_analyse(struct ir_func *f);    /* order, dominators, loops, block depth */
int dominates(const struct block *a, const struct block *b);
int in_loop(const struct block *b, const struct loop *l);
struct block *opt_block(struct ir_func *f, struct block *after, int depth);
void set_jump(struct ins *term, struct block *t);
void retarget(struct block *b, struct block *from, struct block *to);
int phi_index(const struct ins *phi, const struct block *pred);
void phi_add(struct ins *phi, struct block *pred, int v);
void pass_frequencies(struct ir_func *f);
void estimate_frequencies(void);         /* the same, right after cfg_analyse() */
void pass_cfg(struct ir_func *f);
void pass_rotate(struct ir_func *f);

/* ---- def/use information ---------------------------------------------- */

struct defs {
    struct ins **def;           /* the only definition of a vreg, or NULL */
    struct block **blk;         /* its block */
    int *uses;                  /* number of operands that read it */
    int cap;                    /* vregs made later are not in the tables */
};
void find_defs(struct ir_func *f, struct defs *d);      /* in tmpmem */
void find_defs_room(struct ir_func *f, struct defs *d, int n);
struct ins *ins_copy(struct ins *i);    /* unlinked duplicate with its own operand lists */

/* ---- optfold.c: constants --------------------------------------------- */

int fold_int(int op, int ty, uint64_t a, uint64_t b, uint64_t *r);
int fold_ins(const struct ins *i, uint64_t a, uint64_t b, uint64_t *r);

/* ---- optmem.c: what memory accesses touch ------------------------------ */

enum { REF_SLOT, REF_SYM, REF_PTR };

struct ref {
    int kind;
    int id;                     /* REF_SLOT: the slot; REF_PTR: the vreg with the address */
    int var;                    /* address vreg if a variable index is involved, else -1 */
    struct symbol *sym;
    uint32_t off;               /* from the start of the object, or from id or var */
    uint32_t size;
};
void mem_analyse(struct ir_func *f, struct defs *d);    /* which slots escape */
int constant_object(const struct symbol *s);     /* never changes */
struct ref mem_ref(int addr, uint32_t off, uint32_t size);
int same_place(const struct ref *a, const struct ref *b);       /* exactly the same bytes */
int may_alias(const struct ref *a, const struct ref *b);
int call_may_write(const struct ref *r);
int call_may_read(const struct ref *r);
int slot_escapes(int slot);
int always_valid(const struct ref *r);  /* can be read at any time without a fault */

/* ---- the passes ------------------------------------------------------- */

void pass_mem2reg(struct ir_func *f);           /* optssa.c */
void pass_out_of_ssa(struct ir_func *f);
void pass_value(struct ir_func *f);             /* optval.c: folding, GVN, load elimination */
void pass_dce(struct ir_func *f);
void pass_split_slots(struct ir_func *f);       /* optslot.c */
void pass_dead_stores(struct ir_func *f);
void pass_expand64(struct ir_func *f);          /* opt64.c */
int inline_calls(struct ir_func *f);            /* optinline.c */
void bottom_up(struct symbol *unit, void (*work)(struct ir_func *f));

void make_preheaders(struct ir_func *f);        /* optloop.c */
void pass_licm(struct ir_func *f);
void pass_ivs(struct ir_func *f);
void pass_settle(struct ir_func *f);
void pass_bases(struct ir_func *f);             /* optbase.c */

#endif
