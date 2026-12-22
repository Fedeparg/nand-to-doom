/* GNU __builtin_ functions, as far as the external test suites need them.
 * Not part of N2D-C: our own sources never use them. */
#include <string.h>
#include "ncc1.h"

/* Signatures: result then arguments. v void, i int, u unsigned, L long long,
 * U unsigned long long, d double, f float, p void *, s const char *, '.' variadic. */
static const struct {
    const char *name;
    int id;
    const char *sig;
} builtins[] = {
    {"alloca", B_ALLOCA, "pu"}, {"expect", B_EXPECT, "iii"}, {"constant_p", B_CONSTANT_P, NULL},
    {"trap", B_TRAP, "v"}, {"unreachable", B_UNREACHABLE, "v"},
    {"clz", B_CLZ, "iu"}, {"clzl", B_CLZ, "iu"}, {"clzll", B_CLZLL, "iU"},
    {"ctz", B_CTZ, "iu"}, {"ctzl", B_CTZ, "iu"}, {"ctzll", B_CTZLL, "iU"},
    {"popcount", B_POPCOUNT, "iu"}, {"popcountl", B_POPCOUNT, "iu"},
    {"popcountll", B_POPCOUNTLL, "iU"}, {"parity", B_PARITY, "iu"}, {"parityl", B_PARITY, "iu"},
    {"parityll", B_PARITYLL, "iU"}, {"ffs", B_FFS, "ii"}, {"ffsl", B_FFS, "ii"},
    {"ffsll", B_FFSLL, "iL"}, {"clrsb", B_CLRSB, "ii"}, {"clrsbl", B_CLRSB, "ii"},
    {"clrsbll", B_CLRSBLL, "iL"}, {"bswap16", B_BSWAP16, "uu"}, {"bswap32", B_BSWAP32, "uu"},
    {"bswap64", B_BSWAP64, "UU"},
    {"inf", B_INF, "d"}, {"inff", B_INFF, "f"}, {"infl", B_INF, "d"}, {"huge_val", B_INF, "d"},
    {"huge_valf", B_INFF, "f"}, {"huge_vall", B_INF, "d"}, {"nan", B_NAN, "ds"},
    {"nanf", B_NANF, "fs"}, {"nanl", B_NAN, "ds"},
    {"isunordered", B_ISUNORD, NULL}, {"isless", B_ISLT, NULL}, {"islessequal", B_ISLE, NULL},
    {"isgreater", B_ISGT, NULL}, {"isgreaterequal", B_ISGE, NULL}, {"islessgreater", B_ISLG, NULL},
    {"isnan", B_ISNAN, NULL}, {"isinf", B_ISINF, NULL}, {"isinf_sign", B_ISINF, NULL},
    {"isinff", B_ISINF, NULL}, {"isinfl", B_ISINF, NULL}, {"isnanf", B_ISNAN, NULL},
    {"isnanl", B_ISNAN, NULL},
    {"conj", B_CONJ, NULL}, {"conjf", B_CONJ, NULL}, {"conjl", B_CONJ, NULL},
    {"creal", B_CREAL, NULL}, {"crealf", B_CREAL, NULL}, {"creall", B_CREAL, NULL},
    {"cimag", B_CIMAG, NULL}, {"cimagf", B_CIMAG, NULL}, {"cimagl", B_CIMAG, NULL},
    {"isfinite", B_ISFINITE, NULL}, {"finite", B_ISFINITE, NULL},
    {"signbit", B_SIGNBIT, "id"}, {"signbitf", B_SIGNBITF, "if"}, {"signbitl", B_SIGNBIT, "id"},
    {"fabs", B_FABS, "dd"}, {"fabsf", B_FABSF, "ff"}, {"fabsl", B_FABS, "dd"},
    {"copysign", B_COPYSIGN, "ddd"}, {"copysignf", B_COPYSIGNF, "fff"},
    {"copysignl", B_COPYSIGN, "ddd"},
    {"classify_type", B_CLASSIFY_TYPE, NULL}, {"prefetch", B_PREFETCH, "vp."},
    {"frame_address", B_FRAME_ADDRESS, "pu"}, {"return_address", B_RETURN_ADDRESS, "pu"},
    {"object_size", B_OBJECT_SIZE, "upi"}, {"assume_aligned", B_ASSUME_ALIGNED, "ppu."},
    {"add_overflow", B_ADD_OVERFLOW, NULL}, {"sub_overflow", B_SUB_OVERFLOW, NULL},
    {"mul_overflow", B_MUL_OVERFLOW, NULL},
    /* plain library functions */
    {"abort", B_LIB, "v"}, {"exit", B_LIB, "vi"}, {"_exit", B_LIB, "vi"},
    {"memcpy", B_LIB, "pppu"}, {"memmove", B_LIB, "pppu"}, {"mempcpy", B_LIB, "pppu"},
    {"memset", B_LIB, "ppiu"}, {"memcmp", B_LIB, "ippu"}, {"memchr", B_LIB, "ppiu"},
    {"strlen", B_LIB, "us"}, {"strnlen", B_LIB, "usu"}, {"strcpy", B_LIB, "pps"},
    {"stpcpy", B_LIB, "pps"}, {"strncpy", B_LIB, "ppsu"}, {"strcat", B_LIB, "pps"},
    {"strncat", B_LIB, "ppsu"}, {"strcmp", B_LIB, "iss"}, {"strncmp", B_LIB, "issu"},
    {"strchr", B_LIB, "psi"}, {"strrchr", B_LIB, "psi"}, {"strstr", B_LIB, "pss"},
    {"strspn", B_LIB, "uss"}, {"strcspn", B_LIB, "uss"}, {"strpbrk", B_LIB, "pss"},
    {"strdup", B_LIB, "ps"},
    {"malloc", B_LIB, "pu"}, {"calloc", B_LIB, "puu"}, {"realloc", B_LIB, "ppu"},
    {"free", B_LIB, "vp"}, {"abs", B_LIB, "ii"}, {"labs", B_LIB, "ii"}, {"llabs", B_LIB, "LL"},
    {"printf", B_LIB, "is."}, {"sprintf", B_LIB, "ips."}, {"snprintf", B_LIB, "ipus."},
    {"fprintf", B_LIB, "ips."}, {"puts", B_LIB, "is"}, {"putchar", B_LIB, "ii"},
    {"vprintf", B_LIB, "isp"}, {"vsprintf", B_LIB, "ipsp"}, {"vsnprintf", B_LIB, "ipusp"},
    {"isdigit", B_LIB, "ii"}, {"isprint", B_LIB, "ii"}, {"isalpha", B_LIB, "ii"},
    {"toupper", B_LIB, "ii"}, {"tolower", B_LIB, "ii"},
    {"sqrt", B_LIB, "dd"}, {"sqrtf", B_LIB, "ff"}, {"sin", B_LIB, "dd"}, {"cos", B_LIB, "dd"},
    {"pow", B_LIB, "ddd"}, {"floor", B_LIB, "dd"}, {"ceil", B_LIB, "dd"}, {"exp", B_LIB, "dd"},
    {"log", B_LIB, "dd"}, {"fmod", B_LIB, "ddd"},
};

static struct type *sig_type(int c)
{
    switch (c) {
    case 'i': return ty_int;
    case 'u': return ty_uint;
    case 'L': return ty_llong;
    case 'U': return ty_ullong;
    case 'd': return ty_double;
    case 'f': return ty_float;
    case 'p': return ty_voidp;
    case 's': return ptr_to(qualify(ty_char, Q_CONST));
    default: return ty_void;
    }
}

static struct type *sig_func(const char *sig)
{
    struct param *head = NULL, **tail = &head, *p;
    const char *s;
    int variadic = 0;

    for (s = sig + 1; *s; s++) {
        if (*s == '.') {
            variadic = 1;
            break;
        }
        p = NEW(&perm, struct param);
        p->type = sig_type(*s);
        *tail = p;
        tail = &p->next;
    }
    return func_type(sig_type(sig[0]), head, variadic, 0);
}

static struct node *call_lib(const char *name, const char *sig, struct arg *args, loc_t loc)
{
    struct symbol *s = runtime_symbol(name);
    struct node *f = new_node(N_ADDR, ptr_to(sig_func(sig)), loc);

    f->a = mk_var(s, loc);
    return mk_call(f, args, loc);
}

static struct arg *one_arg(struct node *a, struct arg *rest)
{
    struct arg *g = NEW(&fnmem, struct arg);

    g->e = a;
    g->next = rest;
    return g;
}

/* A value used more than once: evaluate it into a hidden local. */
static struct node *temp_value(struct node *e, struct node **init)
{
    struct symbol *s = new_local(NULL, unqual(e->type), e->loc);
    struct node *a = mk_assign(mk_var(s, e->loc), e, e->loc);

    if (*init) {
        struct node *c = new_node(N_COMMA, a->type, e->loc);
        c->a = *init;
        c->b = a;
        a = c;
    }
    *init = a;
    return mk_var(s, e->loc);
}

static struct node *after(struct node *init, struct node *e)
{
    struct node *c;

    if (!init || e->op == N_ERROR)
        return e;
    c = new_node(N_COMMA, unqual(e->type), e->loc);
    c->a = init;
    c->b = e;
    return c;
}

static struct node *num(uint64_t v, loc_t loc)
{
    return mk_num(ty_int, v, loc);
}

/* Bits of a floating value as an unsigned integer. */
static struct node *fp_bits(struct node *v, loc_t loc)
{
    struct type *t = type_size(v->type) == 4 ? ty_uint : ty_ullong;

    return mk_deref(mk_cast(mk_addr(v, loc), ptr_to(t)), loc);
}

static struct node *fp_const(struct type *t, uint64_t bits32, uint64_t bits64, loc_t loc)
{
    return mk_num(t, t->kind == TY_FLOAT ? bits32 : bits64, loc);
}

static struct node *float_builtin(int id, struct arg *args, loc_t loc)
{
    struct node *init = NULL, *x, *y = NULL, *r;
    struct type *t;

    if (!args || args->e->op == N_ERROR || (args->next && args->next->e->op == N_ERROR))
        return new_node(N_ERROR, ty_int, loc);
    t = unqual(args->e->type);
    if (args->next)
        t = usual_arith(t, args->next->e->type);
    if (!is_float(t))
        t = ty_double;
    x = temp_value(mk_cast(args->e, t), &init);
    if (args->next)
        y = temp_value(mk_cast(args->next->e, t), &init);
    else if (id < B_ISNAN)
        fatal_at(loc, "too few arguments in a call");
    switch (id) {
    case B_ISNAN: r = mk_binary(N_NE, x, x, loc); break;
    case B_ISINF:
        r = mk_binary(N_SUB, mk_binary(N_GT, x, fp_const(t, 0x7f7fffff, 0x7fefffffffffffffu, loc), loc),
                      mk_binary(N_LT, x, fp_const(t, 0xff7fffff, 0xffefffffffffffffu, loc), loc), loc);
        break;
    case B_ISFINITE:
        r = mk_binary(N_EQ, mk_binary(N_SUB, x, x, loc), num(0, loc), loc);
        break;
    case B_ISUNORD:
        r = mk_binary(N_OR, mk_binary(N_NE, x, x, loc), mk_binary(N_NE, y, y, loc), loc);
        break;
    case B_ISLT: r = mk_binary(N_LT, x, y, loc); break;
    case B_ISLE: r = mk_binary(N_LE, x, y, loc); break;
    case B_ISGT: r = mk_binary(N_GT, x, y, loc); break;
    case B_ISGE: r = mk_binary(N_GE, x, y, loc); break;
    default:
        r = mk_binary(N_OR, mk_binary(N_LT, x, y, loc), mk_binary(N_GT, x, y, loc), loc);
        break;
    }
    return after(init, r);
}

static struct node *sign_builtin(int id, struct arg *args, loc_t loc)
{
    struct node *init = NULL, *x, *b, *sign;

    x = temp_value(args->e, &init);
    b = fp_bits(x, loc);
    sign = mk_num(unqual(b->type), (uint64_t)1 << (type_size(b->type) * 8 - 1), loc);
    if (id == B_SIGNBIT || id == B_SIGNBITF)
        return after(init, mk_binary(N_NE, mk_binary(N_AND, b, sign, loc), num(0, loc), loc));
    if (id == B_FABS || id == B_FABSF) {
        b = mk_assign(b, mk_binary(N_AND, b, mk_unary(N_BITNOT, sign, loc), loc), loc);
    } else {
        struct node *y = fp_bits(temp_value(args->next->e, &init), loc);
        b = mk_assign(b, mk_binary(N_OR, mk_binary(N_AND, b, mk_unary(N_BITNOT, sign, loc), loc),
                                   mk_binary(N_AND, y, sign, loc), loc), loc);
    }
    return after(after(init, b), mk_cast(x, x->type));
}

/* __builtin_{add,sub,mul}_overflow for operands of up to 64 bits. */
static struct node *overflow_builtin(int id, struct arg *args, loc_t loc)
{
    int op = id == B_ADD_OVERFLOW ? N_ADD : id == B_SUB_OVERFLOW ? N_SUB : N_MUL;
    struct node *init = NULL, *x, *y, *r, *p, *ov;
    struct type *rt, *w;

    if (!args || !args->next || !args->next->next || args->next->next->e->type->kind != TY_PTR) {
        error_at(loc, "invalid arguments to an overflow builtin");
        return new_node(N_ERROR, ty_int, loc);
    }
    rt = unqual(args->next->next->e->type->base);
    if (type_size(rt) > 4 || type_size(args->e->type) > 4 || type_size(args->next->e->type) > 4) {
        error_at(loc, "64-bit overflow builtins are not supported");
        return new_node(N_ERROR, ty_int, loc);
    }
    w = op == N_MUL && is_unsigned(args->e->type) && is_unsigned(args->next->e->type) ? ty_ullong
                                                                                    : ty_llong;
    x = mk_cast(args->e, w);
    y = mk_cast(args->next->e, w);
    r = temp_value(mk_binary(op, x, y, loc), &init);
    p = temp_value(args->next->next->e, &init);
    ov = mk_binary(N_NE, mk_cast(mk_cast(r, rt), w), r, loc);
    if (w == ty_ullong && !is_unsigned(rt))
        ov = mk_binary(N_OR, ov, mk_binary(N_GT, r, mk_num(ty_ullong, 0x7fffffff, loc), loc), loc);
    return after(after(init, mk_assign(mk_deref(p, loc), mk_cast(r, rt), loc)), ov);
}

static struct node *helper(const char *name, const char *sig, struct node *a, loc_t loc)
{
    return call_lib(name, sig, one_arg(a, NULL), loc);
}

static struct node *expand(int id, struct arg *args, loc_t loc)
{
    struct node *n, *x = args ? args->e : NULL, *init = NULL;

    switch (id) {
    case B_ALLOCA:
        n = new_node(N_ALLOCA, ty_voidp, loc);
        n->a = x;
        return n;
    case B_EXPECT:
        return after(mk_cast(args->next->e, ty_void), x);
    case B_TRAP: case B_UNREACHABLE:
        n = new_node(N_BUILTIN, ty_void, loc);
        n->val = B_TRAP;
        return n;
    case B_CLZ: return helper("__clzsi2", "iu", x, loc);
    case B_CLZLL: return helper("__clzdi2", "iU", x, loc);
    case B_CTZ: return helper("__ctzsi2", "iu", x, loc);
    case B_CTZLL: return helper("__ctzdi2", "iU", x, loc);
    case B_POPCOUNT: return helper("__popcountsi2", "iu", x, loc);
    case B_PARITY: return mk_binary(N_AND, helper("__popcountsi2", "iu", x, loc), num(1, loc), loc);
    case B_POPCOUNTLL: case B_PARITYLL:
        x = temp_value(x, &init);
        n = mk_binary(N_ADD, helper("__popcountsi2", "iu", mk_cast(x, ty_uint), loc),
                      helper("__popcountsi2", "iu",
                             mk_cast(mk_binary(N_SHR, x, num(32, loc), loc), ty_uint), loc), loc);
        if (id == B_PARITYLL)
            n = mk_binary(N_AND, n, num(1, loc), loc);
        return after(init, n);
    case B_FFS: case B_FFSLL: {
        struct node *c = new_node(N_COND, ty_int, loc);
        x = temp_value(x, &init);
        c->a = x;
        c->b = mk_binary(N_ADD, id == B_FFS ? helper("__ctzsi2", "iu", mk_cast(x, ty_uint), loc)
                                            : helper("__ctzdi2", "iU", mk_cast(x, ty_ullong), loc),
                         num(1, loc), loc);
        c->c = num(0, loc);
        return after(init, c);
    }
    case B_CLRSB: case B_CLRSBLL: {
        /* leading sign bits: clz of ((x ^ x >> top) << 1 | 1) */
        struct type *u = id == B_CLRSB ? ty_uint : ty_ullong;
        x = temp_value(x, &init);
        n = mk_binary(N_XOR, x, mk_binary(N_SHR, x, num(id == B_CLRSB ? 31 : 63, loc), loc), loc);
        n = mk_binary(N_OR, mk_binary(N_SHL, mk_cast(n, u), num(1, loc), loc), num(1, loc), loc);
        n = id == B_CLRSB ? helper("__clzsi2", "iu", n, loc) : helper("__clzdi2", "iU", n, loc);
        return after(init, n);
    }
    case B_BSWAP16:
        x = temp_value(mk_cast(x, ty_ushort), &init);
        n = mk_binary(N_OR, mk_binary(N_SHL, x, num(8, loc), loc),
                      mk_binary(N_SHR, x, num(8, loc), loc), loc);
        return after(init, mk_cast(n, ty_ushort));
    case B_BSWAP32: return helper("__bswapsi2", "uu", x, loc);
    case B_BSWAP64: return helper("__bswapdi2", "UU", x, loc);
    case B_INF: return mk_num(ty_double, 0x7ff0000000000000u, loc);
    case B_INFF: return mk_num(ty_float, 0x7f800000u, loc);
    case B_NAN: return mk_num(ty_double, 0x7ff8000000000000u, loc);
    case B_NANF: return mk_num(ty_float, 0x7fc00000u, loc);
    case B_SIGNBIT: case B_SIGNBITF: case B_FABS: case B_FABSF: case B_COPYSIGN: case B_COPYSIGNF:
        return sign_builtin(id, args, loc);
    case B_PREFETCH: return mk_cast(x, ty_void);
    case B_FRAME_ADDRESS: case B_RETURN_ADDRESS:
        if (x->op != N_NUM || x->val != 0)
            return after(mk_cast(x, ty_void), mk_num(ty_voidp, 0, loc));
        n = new_node(N_BUILTIN, ty_voidp, loc);
        n->val = (uint64_t)id;
        return n;
    case B_OBJECT_SIZE:
        return after(mk_cast(x, ty_void),
                     mk_num(ty_uint, args->next->e->op == N_NUM && args->next->e->val >= 2
                                         ? 0 : 0xffffffffu, loc));
    case B_ASSUME_ALIGNED: return x;
    default:
        ice("builtin");
        return NULL;
    }
}

static struct node *classify_type(struct type *t, loc_t loc)
{
    int c = t->kind == TY_VOID ? 0 : is_integer(t) ? 1 : t->kind == TY_PTR ? 5 : is_float(t) ? 8
        : t->kind == TY_STRUCT ? 12 : t->kind == TY_UNION ? 13 : -1;

    return num((uint64_t)(int64_t)c, loc);
}

/* At an identifier followed by '('. */
struct node *builtin_call(struct name *n, loc_t loc)
{
    const char *base = n->text;
    size_t i;
    int prefixed = 0;
    struct arg *args, *a;
    const char *s;

    if (strncmp(base, "__builtin_", 10) == 0) {
        base += 10;
        prefixed = 1;
    } else if (strcmp(base, "alloca") != 0) {
        return NULL;
    }
    for (i = 0; i < sizeof builtins / sizeof builtins[0]; i++)
        if (strcmp(builtins[i].name, base) == 0)
            break;
    if (i == sizeof builtins / sizeof builtins[0]) {
        if (prefixed)
            fatal_at(loc, "unknown builtin function '%s'", n->text);
        return NULL;
    }
    next();
    next();
    args = parse_args();
    for (a = args; a; a = a->next)
        if (a->e->op == N_ERROR)
            return a->e;
    if (builtins[i].id == B_LIB)
        return call_lib(base, builtins[i].sig, args, loc);
    switch (builtins[i].id) {
    case B_CONSTANT_P:
        if (!args)
            break;
        return num(args->e->op == N_NUM
                   || (args->e->op == N_ADDR && args->e->a->op == N_VAR
                       && args->e->a->u.sym->is_string), loc);
    case B_CLASSIFY_TYPE:
        if (!args)
            break;
        return classify_type(args->e->type, loc);
    case B_ISUNORD: case B_ISLT: case B_ISLE: case B_ISGT: case B_ISGE: case B_ISLG:
    case B_ISNAN: case B_ISINF: case B_ISFINITE:
        return float_builtin(builtins[i].id, args, loc);
    case B_CONJ: case B_CREAL: case B_CIMAG:
        if (!args || !is_complex(args->e->type))
            break;
        return builtins[i].id == B_CONJ ? cx_unary(N_BITNOT, args->e, loc)
                                        : cx_part(args->e, builtins[i].id == B_CIMAG, loc);
    case B_ADD_OVERFLOW: case B_SUB_OVERFLOW: case B_MUL_OVERFLOW:
        return overflow_builtin(builtins[i].id, args, loc);
    case B_EXPECT:                      /* keeps the type wide enough */
        if (!args || !args->next)
            break;
        return expand(B_EXPECT, args, loc);
    default:
        for (s = builtins[i].sig + 1, a = args; *s && *s != '.'; s++, a = a->next) {
            if (!a)
                break;
            a->e = convert_assign(a->e, sig_type(*s), "argument passing", loc);
            if (a->e->op == N_ERROR)
                return a->e;
        }
        if ((*s && *s != '.') || (a && *s != '.'))
            break;
        return expand(builtins[i].id, args, loc);
    }
    error_at(loc, "wrong number of arguments to '%s'", n->text);
    return new_node(N_ERROR, ty_int, loc);
}
