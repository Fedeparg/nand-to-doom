/* ncc1: C99 compiler proper for RV32IMA/ILP32. Shared declarations.
 *
 * Conventions that keep the output independent of the host:
 *  - target integers live in uint64_t/uint32_t and are truncated explicitly;
 *  - floating constants are bit patterns, folded by fp.c in integer code;
 *  - nothing is ordered or hashed by pointer value;
 *  - no two side-effecting calls in one argument list or expression. */
#ifndef NCC1_H
#define NCC1_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

/* ---- util.c: memory, buffers, names, diagnostics ---------------------- */

struct arena {
    struct chunk *chunks;       /* chunk in use first */
    struct chunk *spare;        /* chunks kept across resets */
};

extern struct arena perm;       /* lives until exit */
extern struct arena fnmem;      /* AST of the current external declaration */
extern struct arena bemem;      /* back end, reset per function */
extern struct arena tmpmem;     /* scratch of one optimiser pass */

void *arena_alloc(struct arena *a, size_t n);   /* zeroed, 8-aligned */
void arena_reset(struct arena *a);
void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
size_t memory_used(void);

#define NEW(a, T) ((T *)arena_alloc((a), sizeof(T)))
#define NEWN(a, T, n) ((T *)arena_alloc((a), sizeof(T) * (size_t)(n)))

struct buf {                    /* growable byte buffer */
    unsigned char *p;
    size_t len, cap;
};
void buf_need(struct buf *b, size_t extra);
void buf_putc(struct buf *b, int c);
void buf_puts(struct buf *b, const char *s);
void buf_mem(struct buf *b, const void *p, size_t n);
/* %s %d %u %x %c %% only */
void buf_fmt(struct buf *b, const char *fmt, ...);
void buf_vfmt(struct buf *b, const char *fmt, va_list ap);

struct name {                   /* interned identifier */
    struct name *hnext;
    struct symbol *sym;         /* current ordinary binding */
    struct symbol *tag;         /* current struct/union/enum tag binding */
    struct symbol *ext;         /* the entity with linkage of this name, visible or not */
    uint32_t hash;
    int len;
    int kw;                     /* keyword token or 0 */
    char text[1];
};
struct name *intern(const char *s, size_t len);
struct name *intern_s(const char *s);

typedef uint32_t loc_t;         /* file index << 20 | line */
int file_index(const char *name);
#define MAX_LINE 0xfffffu
#define MKLOC(file, line) ((loc_t)(((uint32_t)(file) << 20) | ((line) & MAX_LINE)))

extern int nerrors;
extern int opt_warn;
void error_at(loc_t loc, const char *fmt, ...);
void fatal_at(loc_t loc, const char *fmt, ...);
void warn_at(loc_t loc, const char *fmt, ...);
void fatal(const char *fmt, ...);
void ice(const char *what);     /* internal compiler error */
/* Around every recursion that follows the nesting of the input: beyond MAX_NESTING levels
 * the input is refused, before the stack overflows. */
#define MAX_NESTING 5000
extern int nest_depth;
void nest_in(loc_t loc);
#define nest_out() ((void)nest_depth--)

/* ---- lex.c ------------------------------------------------------------ */

enum tok {
    T_EOF = 0,
    /* single characters use their ASCII code */
    T_IDENT = 256, T_INTCON, T_FLTCON, T_STRING,
    T_ARROW, T_INC, T_DEC, T_SHL, T_SHR, T_LE, T_GE, T_EQ, T_NE, T_ANDAND, T_OROR,
    T_ELLIPSIS,
    T_ASSIGNOPS,
    T_MULEQ = T_ASSIGNOPS, T_DIVEQ, T_MODEQ, T_ADDEQ, T_SUBEQ, T_SHLEQ, T_SHREQ, T_ANDEQ,
    T_XOREQ, T_OREQ,
    T_KEYWORDS,
    K_AUTO = T_KEYWORDS, K_BREAK, K_CASE, K_CHAR, K_CONST, K_CONTINUE, K_DEFAULT, K_DO, K_DOUBLE,
    K_ELSE, K_ENUM, K_EXTERN, K_FLOAT, K_FOR, K_GOTO, K_IF, K_INLINE, K_INT, K_LONG, K_REGISTER,
    K_RESTRICT, K_RETURN, K_SHORT, K_SIGNED, K_SIZEOF, K_STATIC, K_STRUCT, K_SWITCH, K_TYPEDEF,
    K_UNION, K_UNSIGNED, K_VOID, K_VOLATILE, K_WHILE, K_BOOL, K_COMPLEX, K_STATIC_ASSERT,
    K_NORETURN, K_ALIGNOF, K_GENERIC, K_ALIGNAS, K_ATTRIBUTE, K_EXTENSION, K_ASM, K_TYPEOF, K_LABEL,
    K_VA_LIST, K_VA_START, K_VA_ARG, K_VA_END, K_VA_COPY, K_OFFSETOF, K_TYPES_COMPATIBLE,
    K_CHOOSE_EXPR, K_REAL, K_IMAG
};

struct token {
    int kind;
    loc_t loc;
    struct name *name;          /* T_IDENT and keywords */
    uint64_t val;               /* T_INTCON value or T_FLTCON bits */
    struct type *type;          /* type of a constant; element type of T_STRING */
    unsigned char *str;         /* T_STRING: target representation, no terminator added */
    uint32_t len;               /* T_STRING: number of elements */
    int imag;                   /* constants: with the GNU suffix i */
};
extern struct token tok;        /* current token */
extern int pack_align;          /* #pragma pack in force, 0: none */
void lex_open(const char *path);
void next(void);
struct token *peek(void);       /* token after the current one */
const char *tok_text(struct token *t);

/* ---- fp.c: IEEE-754 arithmetic on bit patterns ------------------------ */

enum { FP32, FP64 };
uint64_t fp_add(int f, uint64_t a, uint64_t b);
uint64_t fp_sub(int f, uint64_t a, uint64_t b);
uint64_t fp_mul(int f, uint64_t a, uint64_t b);
uint64_t fp_div(int f, uint64_t a, uint64_t b);
uint64_t fp_neg(int f, uint64_t a);
int fp_cmp(int f, uint64_t a, uint64_t b);      /* -1 0 1, 2 = unordered */
int fp_iszero(int f, uint64_t a);
uint64_t fp_conv(int from, int to, uint64_t a);
uint64_t fp_from_int(int f, uint64_t v, int is_signed);
uint64_t fp_to_int(int f, uint64_t a, int is_signed, int bits);
uint64_t fp_parse(int f, const char *s, int *ok);   /* decimal or hex literal, no suffix */

/* ---- type.c ----------------------------------------------------------- */

enum tykind {
    TY_VOID, TY_BOOL, TY_CHAR, TY_SCHAR, TY_UCHAR, TY_SHORT, TY_USHORT, TY_INT, TY_UINT, TY_LONG,
    TY_ULONG, TY_LLONG, TY_ULLONG, TY_FLOAT, TY_DOUBLE, TY_LDOUBLE, TY_ENUM, TY_PTR, TY_ARRAY,
    TY_FUNC, TY_STRUCT, TY_UNION, TY_COMPLEX, TY_NKINDS
};
enum { Q_CONST = 1, Q_VOLATILE = 2, Q_RESTRICT = 4 };

struct type {
    uint8_t kind;
    uint8_t quals;
    uint8_t complete;           /* arrays: length known */
    uint8_t variadic;           /* functions */
    uint8_t oldstyle;           /* functions without a prototype */
    uint8_t is_vla;             /* arrays: length only known at run time */
    uint8_t prec;               /* long long kinds: width in bits, 0 for 64 (see bf_type) */
    uint32_t align;             /* explicit or natural; records: see rec */
    uint32_t len;               /* arrays */
    struct type *base;          /* pointee, element, return type, enum's integer type */
    struct type *unqual;        /* unqualified version (self when unqualified) */
    struct param *params;
    struct record *rec;         /* struct/union/enum identity */
    struct type *ptr_cache;
    struct node *vla_len;       /* length expression until the declaration is reached */
    struct symbol *vla_size;    /* hidden variable with the size in bytes */
};

struct param {
    struct param *next;
    struct type *type;
    struct name *name;
    struct symbol *sym;
    struct node *size_expr;     /* variable length of an array parameter's outer dimension */
    loc_t loc;
};

struct member {
    struct member *next;
    struct name *name;          /* NULL: anonymous struct/union or unnamed bit-field */
    struct type *type;
    uint32_t off;               /* byte offset; bit-fields: of the access unit */
    uint8_t is_bf;
    uint8_t packed;             /* may be misaligned */
    uint8_t bitoff, bitwidth;   /* within the access unit */
    uint8_t unit;               /* access unit in bytes: 1 2 4 8; 3 5 6 7 at the end of a packed record */
};

struct record {
    struct name *tag;
    struct member *members;
    uint32_t size, align;
    uint8_t complete;
    uint8_t flex;               /* ends in a flexible array member */
    uint8_t being_defined;
    int id;
    loc_t loc;
};

extern struct type *ty_void, *ty_bool, *ty_char, *ty_schar, *ty_uchar, *ty_short, *ty_ushort,
    *ty_int, *ty_uint, *ty_long, *ty_ulong, *ty_llong, *ty_ullong, *ty_float, *ty_double,
    *ty_ldouble, *ty_voidp;

void types_init(void);
struct type *new_type(int kind);
struct type *ptr_to(struct type *t);
struct type *array_of(struct type *t, uint32_t len, int complete);
struct type *func_type(struct type *ret, struct param *params, int variadic, int oldstyle);
struct type *qualify(struct type *t, int quals);
struct type *unqual(struct type *t);
struct type *int_kind(struct type *t);  /* enum -> underlying type, unqualified */
uint32_t type_size(struct type *t);
uint32_t type_align(struct type *t);
uint32_t object_align(struct type *t);     /* of a variable we define: may exceed type_align */
int is_complete(struct type *t);
int is_integer(struct type *t);
int is_float(struct type *t);
int is_arith(struct type *t);
int is_scalar(struct type *t);
int has_effects(struct node *n);                /* conservative */
struct type *bf_type(int uns, int width);       /* value of a 33..63-bit bit-field */
int is_unsigned(struct type *t);
int is_record(struct type *t);
int is_vla(struct type *t);     /* size not a constant (looks through arrays) */
int is_vm(struct type *t);      /* variably modified */
int is_charish(struct type *t);
struct type *promote(struct type *t);
struct type *usual_arith(struct type *a, struct type *b);
int compatible(struct type *a, struct type *b);         /* top-level qualifiers count */
int compatible_unq(struct type *a, struct type *b);     /* ... are ignored */
struct type *composite(struct type *a, struct type *b);
struct member *find_member(struct type *t, struct name *n, uint32_t *off);
void type_name(struct buf *b, struct type *t);
const char *type_str(struct type *t);   /* static ring buffer, for diagnostics */

/* ---- symbols ---------------------------------------------------------- */

enum symkind { SYM_VAR, SYM_FUNC, SYM_TYPEDEF, SYM_ENUMCON, SYM_TAG };
enum linkage { LK_NONE, LK_INTERN, LK_EXTERN };

struct reloc {
    struct reloc *next;
    uint32_t off;
    struct symbol *sym;
    uint32_t add;
};

struct data {                   /* initial contents of a static object */
    unsigned char *bytes;       /* NULL: all zero */
    uint32_t len, cap;          /* bytes present; the rest of the object is zero */
    struct reloc *relocs;       /* ordered by offset */
};

struct symbol {
    struct name *name;
    const char *asmname;        /* assembly name; set lazily for locals */
    struct type *type;
    uint8_t kind, linkage;
    uint8_t is_static_dur;      /* static storage duration */
    uint8_t is_param;
    uint8_t defined;            /* has a definition */
    uint8_t tentative;
    uint8_t is_inline;          /* every declaration so far is a plain "inline" */
    uint8_t is_string;          /* anonymous literal, read-only */
    uint8_t referenced;         /* reached from emitted code or data */
    uint8_t emitted;
    uint8_t addr_taken;
    uint8_t implicit;           /* implicitly declared function */
    uint8_t is_weak;
    uint8_t noreturn;
    uint8_t noinline;
    uint8_t by_ref;             /* the slot holds the address of the object */
    int scope;                  /* depth */
    int slot;                   /* automatic objects: IR slot, -1 none yet */
    uint32_t align;             /* 0: natural */
    uint32_t extra;             /* bytes added by an initialised flexible array */
    uint64_t val;               /* SYM_ENUMCON */
    loc_t loc;
    struct symbol *shadow;      /* binding hidden by this one */
    struct symbol *scope_next;  /* others of the same scope */
    struct symbol *global;      /* block-scope extern: the file-scope entity */
    struct symbol *all_next;    /* statics in definition order */
    struct data *init;
    struct ir_func *fn;
    int ncalls;                 /* optimiser: direct calls in this file */
    uint8_t address_taken;      /* used other than by calling it */
    uint8_t visited, optimised;
    const char *alias;          /* __attribute__((alias)) */
};

/* ---- AST -------------------------------------------------------------- */

enum nodeop {
    N_NUM,                      /* val */
    N_VAR,                      /* sym; lvalue (or function designator) */
    N_ADDR,                     /* &a */
    N_DEREF,                    /* *a, lvalue */
    N_MEMBER,                   /* a.mem, a is a record expression; off */
    N_CAST,                     /* (type)a */
    N_NEG, N_BITNOT, N_LNOT,
    N_ADD, N_SUB, N_MUL, N_DIV, N_MOD, N_AND, N_OR, N_XOR, N_SHL, N_SHR,
    N_EQ, N_NE, N_LT, N_LE, N_GT, N_GE,
    N_LAND, N_LOR,
    N_COND,                     /* a ? b : c */
    N_COMMA,
    N_ASSIGN,                   /* a = b */
    N_ASSIGNOP,                 /* a = (type)((optype)a <val> b); val is the operator */
    N_POSTOP,                   /* same, but the value is the old a */
    N_CALL,                     /* a(args) */
    N_COMPLIT,                  /* compound literal: sym, init */
    N_STMTEXPR,                 /* stmt; value of the last expression statement */
    N_ELVIS,                    /* a ?: b, a already converted */
    N_VA_START, N_VA_ARG, N_VA_COPY,
    N_CPLX,                     /* complex value with the parts a and b */
    N_ALLOCA,                   /* a bytes */
    N_BUILTIN,                  /* val = enum builtin; args */
    N_ERROR
};

struct node {
    uint8_t op;
    uint8_t lval;               /* designates an object */
    uint8_t is_bf;              /* designates a bit-field (mem) */
    uint8_t ice;                /* integer constant expression by the letter */
    uint8_t paren;
    loc_t loc;
    struct type *type;
    struct node *a, *b, *c;
    uint64_t val;
    struct type *optype;
    union {
        struct symbol *sym;
        struct member *mem;
        struct arg *args;
    } u;
    union {
        struct inititem *init;
        struct stmt *stmt;
        uint32_t off;
    } v;
};

struct arg {
    struct arg *next;
    struct node *e;
};

struct inititem {               /* one scalar, string or whole-record store */
    struct inititem *next;
    uint32_t off;
    struct type *type;
    struct member *bf;          /* bit-field target */
    struct node *e;
};

enum stmtkind {
    S_EXPR, S_INIT, S_BLOCK, S_IF, S_WHILE, S_DO, S_FOR, S_SWITCH, S_CASE, S_LABEL, S_GOTO,
    S_BREAK, S_CONTINUE, S_RETURN, S_VLA, S_NOP
};

struct stmt {
    struct stmt *next;          /* in a block */
    uint8_t kind;
    uint8_t is_default;
    loc_t loc;
    struct node *e, *e2, *e3;
    struct stmt *s, *s2;        /* body, else */
    struct symbol *sym;         /* S_INIT, S_VLA */
    struct inititem *init;
    struct label *label;
    struct stmt *cases;         /* S_SWITCH: list through case_next */
    struct stmt *case_next;
    uint64_t lo, hi;            /* S_CASE */
    struct block *blk;          /* irgen */
    struct type *type;
};

struct label {
    struct label *next;
    struct name *name;
    uint8_t defined, used;
    loc_t loc;
    struct block *blk;
};

/* ---- expr.c ----------------------------------------------------------- */

struct node *new_node(int op, struct type *t, loc_t loc);
struct node *mk_num(struct type *t, uint64_t v, loc_t loc);
struct node *mk_var(struct symbol *s, loc_t loc);
struct node *mk_cast(struct node *n, struct type *t);
struct node *mk_binary(int op, struct node *a, struct node *b, loc_t loc);
struct node *raw_binary(int op, struct type *t, struct node *a, struct node *b, loc_t loc);
struct node *mk_unary(int op, struct node *a, loc_t loc);
struct node *mk_assign(struct node *a, struct node *b, loc_t loc);
struct node *mk_deref(struct node *a, loc_t loc);
struct node *mk_addr(struct node *a, loc_t loc);
struct node *mk_member(struct node *a, struct member *m, uint32_t off, struct type *t, loc_t loc);
struct node *rvalue(struct node *n);            /* decay, lvalue conversion */
struct node *convert_assign(struct node *e, struct type *t, const char *what, loc_t loc);
struct node *mk_call(struct node *f, struct arg *args, loc_t loc);
struct arg *parse_args(void);                   /* after '(' */
struct node *expr(void);
struct node *assign_expr(void);
struct node *error_node(loc_t loc);
struct node *mk_comma(struct node *a, struct node *b, loc_t loc);
struct node *mk_cond(struct node *a, struct node *b, struct node *c, loc_t loc);
struct node *mk_member(struct node *a, struct member *m, uint32_t off, struct type *t, loc_t loc);

/* ---- complex.c -------------------------------------------------------- */

struct type *complex_of(struct type *base);
int is_complex(struct type *t);
struct node *cx_make(struct node *re, struct node *im, loc_t loc);
struct node *cx_part(struct node *n, int imag, loc_t loc);      /* __real__, __imag__ */
struct node *cx_truth(struct node *n);
struct node *cx_convert(struct node *n, struct type *t);
struct node *cx_unary(int op, struct node *a, loc_t loc);
struct node *cx_binary(int op, struct node *x, struct node *y, loc_t loc);
struct node *cx_compound(int nodeop, int op, struct node *a, struct node *b, loc_t loc);
struct node *cond_expr(void);
struct node *cond_value(struct node *e, const char *what);
uint64_t const_int(const char *what, struct type **t);
struct node *mk_sizeof(struct type *t, loc_t loc);
struct symbol *string_symbol(struct token *t);
uint64_t trunc_int(struct type *t, uint64_t v); /* wrap to t, sign- or zero-extended */
int const_nonzero(struct node *n);              /* N_NUM of any scalar type */

/* ---- decl.c ----------------------------------------------------------- */

extern struct symbol *statics;                  /* objects and functions, in order */
extern struct symbol *cur_func;
extern int scope_depth;
void parse_unit(void);
int starts_type(struct token *t);
struct type *type_name_parse(void);
void enter_scope(void);
void leave_scope(void);
struct symbol *new_symbol(struct name *n, int kind, struct type *t, loc_t loc);
void bind_sym(struct symbol *s);
struct symbol *implicit_function(struct name *n, loc_t loc);
struct symbol *runtime_symbol(const char *name);
struct symbol *anon_static(struct type *t, const char *prefix);
struct symbol *new_local(struct name *n, struct type *t, loc_t loc);
void local_declaration(void);
void static_assert_decl(void);
void expect(int kind, const char *what);
int accept_tok(int kind);
int starts_decl(void);
void eval_vla_sizes(struct type *t, loc_t loc);
void add_stmt(struct stmt *s);          /* append at cur_tail */
struct label *find_label(struct name *n, loc_t loc);
extern int func_has_vla;
void skip_attributes(void);

/* ---- init.c ----------------------------------------------------------- */

/* Parse an initialiser for an object of type *pt; completes array types. */
struct inititem *parse_initializer(struct type **pt, uint32_t *extra);
/* Evaluate items into static data; error if not constant. */
struct data *static_data(struct inititem *items, uint32_t size);
int items_static(struct inititem *items);       /* could static_data() do it? */
int eval_static(struct node *n, struct symbol **sym, uint64_t *val);

/* ---- stmt.c ----------------------------------------------------------- */

struct stmt *parse_body(void);                  /* compound statement of a function */
struct stmt *compound_stmt(int new_scope);
struct stmt *stmt_expr_body(struct type **t);
extern struct stmt **cur_tail;                  /* where statements are being appended */
struct stmt *new_stmt(int kind, loc_t loc);

/* ---- builtin.c -------------------------------------------------------- */

enum builtin {
    B_NONE, B_ALLOCA, B_EXPECT, B_CONSTANT_P, B_TRAP, B_UNREACHABLE, B_CLZ, B_CTZ, B_CLZLL, B_CTZLL,
    B_POPCOUNT, B_POPCOUNTLL, B_PARITY, B_PARITYLL, B_FFS, B_FFSLL, B_BSWAP16, B_BSWAP32,
    B_BSWAP64, B_LIB, B_INF, B_INFF, B_NAN, B_NANF, B_ISUNORD, B_ISLT, B_ISLE, B_ISGT, B_ISGE,
    B_ISLG, B_SIGNBIT, B_SIGNBITF, B_FABS, B_FABSF, B_COPYSIGN, B_COPYSIGNF, B_CLASSIFY_TYPE,
    B_PREFETCH, B_FRAME_ADDRESS, B_RETURN_ADDRESS, B_OBJECT_SIZE,
    B_CONJ, B_CREAL, B_CIMAG, B_ISNAN, B_ISINF, B_ISFINITE,
    B_ADD_OVERFLOW, B_SUB_OVERFLOW, B_MUL_OVERFLOW, B_CLRSB, B_CLRSBLL, B_ASSUME_ALIGNED
};
struct node *builtin_call(struct name *n, loc_t loc);   /* NULL if not a builtin */

/* ---- IR (see cc/docs/IR.md) ------------------------------------------- */

enum irtype { IT_VOID, IT_I32, IT_I64, IT_F32, IT_F64 };
enum memtype { MT_NONE, MT_S8, MT_U8, MT_S16, MT_U16, MT_I32, MT_I64, MT_F32, MT_F64 };

enum irop {
    IR_NOP,
    IR_CONST,                   /* dst = imm (integer value or FP bits) */
    IR_SLOT,                    /* dst = &slot[slot] + imm */
    IR_SYM,                     /* dst = &sym + imm */
    IR_COPY,                    /* dst = a */
    IR_ADD, IR_SUB, IR_MUL, IR_DIVS, IR_DIVU, IR_REMS, IR_REMU,
    IR_AND, IR_OR, IR_XOR, IR_SHL, IR_SHRS, IR_SHRU,
    IR_NEG, IR_NOT,
    IR_MULHU, IR_MULHS,         /* high word of a 32x32 product, unsigned or signed */
    IR_FADD, IR_FSUB, IR_FMUL, IR_FDIV, IR_FNEG,
    IR_EQ, IR_NE, IR_LTS, IR_LES, IR_LTU, IR_LEU,       /* i32 0/1; operands of type aty */
    IR_FEQ, IR_FNE, IR_FLT, IR_FLE, IR_FGT, IR_FGE,
    IR_SEXT8, IR_ZEXT8, IR_SEXT16, IR_ZEXT16,           /* i32 -> i32 */
    IR_SEXT, IR_ZEXT, IR_TRUNC,                         /* i32 -> i64, i64 -> i32 */
    IR_STOF, IR_UTOF, IR_FTOS, IR_FTOU,                 /* int <-> float */
    IR_FCONV,                   /* f32 <-> f64 */
    IR_BITCAST,                 /* same size, int <-> float */
    IR_LOAD,                    /* dst = mty[a + imm] */
    IR_STORE,                   /* mty[a + imm] = b */
    IR_MEMCPY,                  /* copy imm bytes from b to a */
    IR_MEMZERO,                 /* clear imm bytes at a */
    IR_CALL,                    /* dst[,dst2] = (sym or a)(args) */
    IR_PARAM,                   /* dst[,dst2] = parameter number imm */
    IR_VASTART,                 /* dst = address of the first variadic argument */
    IR_ALLOCA,                  /* dst = new stack block of a bytes, 16-aligned */
    IR_STACKSAVE, IR_STACKRESTORE,
    IR_HI,                      /* dst = %hi(sym + imm); accesses with 'sym' set add the %lo part */
    IR_FRAMEADDR,               /* dst = frame address (imm = 0) or return address (1) */
    IR_PHI,                     /* dst = phi(args), one per predecessor */
    IR_TERMINATORS,
    IR_JMP = IR_TERMINATORS,    /* t */
    IR_BR,                      /* a != 0 ? t : f */
    IR_SWITCH,                  /* a: cases, default t */
    IR_RET,                     /* a (or none), b = high word after legalisation */
    IR_TRAP,                    /* unreachable */
    IR_NOPS
};

enum {
    INS_VOLATILE = 1,
    INS_FUSED = 2,
    INS_PURE = 4                /* call without side effects, does not read memory */
};

struct ir_call {
    int nargs, nfixed;
    int variadic;
    int *args;                  /* vregs */
    uint8_t *types;             /* irtype of each */
    int16_t *locs;              /* after legalisation: 0-7 = a0-a7, 8+n = stack word n */
};

struct ir_phi {
    int n;
    int *args;
    struct block **preds;
};

struct ir_case {
    uint32_t val;
    struct block *blk;
};

struct ir_switch {
    int n;                      /* sorted by unsigned value */
    struct ir_case *cases;
};

struct ins {
    struct ins *prev, *next;
    uint8_t op, ty, aty, mty;
    uint8_t flags;
    uint8_t align;              /* LOAD STORE MEMCPY MEMZERO: known alignment, log2 */
    int32_t dst, dst2, a, b;    /* vregs, -1 = none */
    int32_t slot;
    loc_t loc;
    uint64_t imm;
    struct symbol *sym;
    struct block *t, *f;
    union {
        struct ir_call *call;
        struct ir_phi *phi;
        struct ir_switch *sw;
    } x;
};

struct block {
    struct block *next;         /* layout order */
    struct ins *first, *last;
    int id;
    int mark;
    int depth;                  /* loop nesting estimate */
    uint32_t freq;              /* estimated executions, 256 = once per call; 0: go by depth */
    int npreds;                 /* valid after ir_cfg() */
    struct block **preds;
    /* analysis results of the optimiser (optcfg.c), valid after cfg_analyse() */
    int rpo;                    /* number in reverse postorder */
    struct block *idom, *domchild, *domnext;    /* dominator tree, children by rpo */
    int domin, domout;          /* nesting of tree intervals */
    struct loop *loop;          /* innermost loop */
    /* for the register allocator, set by the last pass that changes the graph */
    struct block *head;         /* header of the innermost loop; for headers, of the next one out */
    int is_head;
};

struct slot {
    uint32_t size, align;
    uint8_t mty;                /* scalar slots: their memory type, else MT_NONE */
    uint8_t is_temp, busy;
    uint8_t is_volatile;
    uint8_t is_incoming;        /* lives in the caller's argument area at 'off' */
    int32_t off;                /* backend: offset from the frame base */
    struct symbol *sym;
};

struct ir_func {
    struct symbol *sym;
    struct block *blocks, *lastb;
    int nblocks;
    uint8_t *vtypes;            /* irtype of each vreg */
    int nvregs, capvregs;
    struct slot *slots;
    int nslots, capslots;
    int nparams;
    uint8_t *ptypes;            /* irtype of each IR parameter */
    int16_t *plocs;             /* after legalisation, per word */
    int variadic;
    int va_words;               /* argument words taken by named parameters */
    int ret_type;
    int has_alloca;
    int calls_setjmp;
    int ssa;                    /* phis allowed, one definition per vreg */
};

/* ir.c */
struct ins *new_ins(struct arena *a, int op);
void ir_append(struct block *b, struct ins *i);
void ir_insert_before(struct block *b, struct ins *pos, struct ins *i);
void ir_remove(struct block *b, struct ins *i);
int new_vreg(struct ir_func *f, int ty);
int new_slot(struct ir_func *f, uint32_t size, uint32_t align, int mty);
struct block *new_block(struct ir_func *f);     /* not yet placed in the layout */
void place_block(struct ir_func *f, struct block *b);
void ir_cfg(struct ir_func *f, struct arena *a);        /* prune, number, compute preds */
int ir_nsuccs(struct ins *term);
struct block *ir_succ(struct ins *term, int i);
int64_t *ir_access_offsets(struct ir_func *f, struct arena *a);
void ir_uses(struct ins *i, void (*fn)(int *v, void *ctx), void *ctx);
void ir_dump(struct ir_func *f, struct buf *b);
void ir_verify(struct ir_func *f, const char *when);
int ir_is_pure(struct ins *i);  /* removable when dst is unused */
extern const char *const irop_name[];
int mt_size(int mty);
int mt_itype(int mty);

/* irgen.c */
struct ir_func *irgen(struct symbol *fn, struct stmt *body, struct param *params, int has_vla);

/* opt.c */
extern int opt_level;
extern int opt_dump, opt_verify;
void optimize_unit(struct symbol *fns);
void optimize_func(struct ir_func *f);
void optimize_late(struct ir_func *f);          /* right before legalisation */
void optimize_lowered(struct ir_func *f);       /* after legalisation; leaves SSA form */

/* legal.c */
struct abi_state { int words; };        /* argument words used so far: 0-7 registers, 8+ stack */
int abi_assign(struct abi_state *s, int itype, int is_vararg);  /* first word number */
void legalize(struct ir_func *f);

/* rv.c, regalloc.c, emit.c: back end */
extern int opt_regs;            /* debugging: number of allocatable registers */
void codegen(struct ir_func *f, struct buf *out);
void emit_unit(struct buf *out);

#endif
