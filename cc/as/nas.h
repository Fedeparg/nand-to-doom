/* nas internals: statement list, symbols, sections and expression values. */
#ifndef N2D_NAS_H
#define N2D_NAS_H

#include <stdint.h>

#include "isa.h"
#include "util.h"

/* Pseudo section indices of a symbol. */
#define SEC_UNDEF (-1)
#define SEC_ABS (-2)
#define SEC_COMMON (-3)

#define BIND_UNSET (-1)

struct sym {
    char *name;
    struct sym *next;   /* hash chain */
    int sec;
    uint32_t value;     /* offset in section, absolute value, or common alignment */
    int64_t num;        /* full value of an absolute symbol: expressions are 64-bit */
    uint32_t size;
    int bind, type, other;
    int def_pass;       /* last pass that defined it */
    int used;           /* referenced by a relocation in the current pass */
    int is_equ;         /* set by .set/.equ, possibly many times */
    int last_sec;       /* what an is_equ symbol was at the end of the last pass */
    uint32_t last_value;
    int64_t last_num;
    int local_label;    /* .L, numeric and internal labels: omitted unless referenced */
    uint32_t outidx;
};

struct reloc {
    uint32_t off;
    int type;
    struct sym *sym;
    uint32_t addend;
};

struct section {
    char *name;
    uint32_t type, flags, entsize, align;
    struct buf data;    /* unused for SHT_NOBITS */
    uint32_t size;
    struct reloc *rel;
    int nrel, caprel;
};

/* A value: num + add - sub. */
struct value {
    int64_t num;
    struct sym *add, *sub;
    int forward;        /* uses a symbol not (yet) defined in this pass */
};

struct stmt {
    int line;
    char *label;        /* label definition, or NULL */
    char *op;           /* mnemonic or directive (lower case), or NULL */
    char *args;
    int grow;           /* branch relaxation flag / minimum LEB128 length */
};

enum mod { M_NONE, M_HI, M_LO, M_PCREL_HI, M_PCREL_LO };

/* State of the current pass. */
extern int pass, final_pass, changed;
extern struct section *cur;
extern int cur_index;
extern struct stmt *stmt;

void error(const char *msg, const char *detail);

struct sym *sym_get(const char *name);
struct sym *sym_dot(void);
struct sym *sym_anon(void);
struct sym *sym_numeric(const char *digits, int forward);
void sym_define(struct sym *s, int sec, uint32_t value);

/* Parse an expression at *p; returns 0 and reports an error if malformed. */
int parse_expr(const char **p, struct value *v);
int parse_whole_expr(const char *s, struct value *v);
int is_const(const struct value *v);

void emit_bytes(const void *p, uint32_t n);
void emit_fill(uint32_t n, unsigned byte);
void emit32(uint32_t w);
void add_reloc(uint32_t off, int type, struct sym *s, uint32_t addend);

/* Split operands at top-level commas; returns the count (at most max + 1). */
int split_args(char *s, char **out, int max);

int assemble_insn(const char *op, char **arg, int nargs);
void reset_hi_records(void);

int write_object(const char *path, struct section **secs, int nsecs, struct sym **syms,
                 int nsyms, const char *source_name);

#endif
