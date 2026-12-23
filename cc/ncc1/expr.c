/* Expressions: parsing, typing, implicit conversions, constant folding. */
#include <stdlib.h>
#include <string.h>
#include "ncc1.h"

static struct node *unary_expr(void);
static struct node *cast_expr(void);

/* ---- construction ----------------------------------------------------- */

struct node *new_node(int op, struct type *t, loc_t loc)
{
    struct node *n = NEW(&fnmem, struct node);

    n->op = (uint8_t)op;
    n->type = t;
    n->loc = loc;
    return n;
}

struct node *error_node(loc_t loc)
{
    return new_node(N_ERROR, ty_int, loc);
}

static int is_err(struct node *n)
{
    return n->op == N_ERROR;
}

uint64_t trunc_int(struct type *t, uint64_t v)
{
    uint64_t sign;
    int bits;

    t = int_kind(t);
    if (t->kind == TY_BOOL)
        return v != 0;
    bits = t->prec ? t->prec : (int)type_size(t) * 8;
    if (bits >= 64)
        return v;
    v &= ((uint64_t)1 << bits) - 1;
    if (t->kind != TY_PTR && !is_unsigned(t)) {
        sign = (uint64_t)1 << (bits - 1);
        v = (v ^ sign) - sign;
    }
    return v;
}

struct node *mk_num(struct type *t, uint64_t v, loc_t loc)
{
    struct node *n = new_node(N_NUM, t, loc);

    n->val = is_float(t) ? v : trunc_int(t, v);
    return n;
}

struct node *mk_var(struct symbol *s, loc_t loc)
{
    struct node *n = new_node(N_VAR, s->type, loc);

    n->u.sym = s->global ? s->global : s;
    n->lval = s->type->kind != TY_FUNC;
    return n;
}

static int fp_fmt(struct type *t)
{
    return t->unqual->kind == TY_FLOAT ? FP32 : FP64;
}

int const_nonzero(struct node *n)
{
    if (is_float(n->type))
        return !fp_iszero(fp_fmt(n->type), n->val);
    return n->val != 0;
}

static int is_null_const(struct node *n)
{
    if (n->op != N_NUM || is_float(n->type) || n->val != 0)
        return 0;
    return is_integer(n->type) || (n->type->kind == TY_PTR && n->type->base == ty_void);
}

/* Array and function designators become pointers. */
struct node *rvalue(struct node *n)
{
    struct node *r;

    if (n->type->kind == TY_ARRAY) {
        if (n->op == N_VAR)
            n->u.sym->addr_taken = 1;
        r = new_node(N_ADDR, ptr_to(n->type->base), n->loc);
        r->a = n;
        if (n->op == N_DEREF) {         /* &*p */
            struct node *p = new_node(N_CAST, r->type, n->loc);
            p->a = n->a;
            if (n->a->op == N_NUM)
                return mk_num(r->type, n->a->val, n->loc);
            return p;
        }
        if (n->op == N_MEMBER && n->lval)       /* folds &((T *)0)->array */
            return mk_cast(mk_addr(n, n->loc), r->type);
        return r;
    }
    if (n->type->kind == TY_FUNC) {
        if (n->op == N_DEREF)
            return n->a;
        r = new_node(N_ADDR, ptr_to(n->type), n->loc);
        r->a = n;
        return r;
    }
    return n;
}

/* Type of n after the integer promotions, which look at bit-field widths. As in GCC the
 * value of an assignment to a bit-field, of ++ and -- on one and of a comma expression that
 * ends in one is still that of the bit-field: '(s.u3 = 7) - 8' is negative. */
static struct type *promoted(struct node *n)
{
    struct node *f = n;

    for (;;) {
        if (f->op == N_ASSIGN || f->op == N_ASSIGNOP || f->op == N_POSTOP)
            f = f->a;
        else if (f->op == N_COMMA)
            f = f->b;
        else
            break;
    }
    if (f->op == N_MEMBER && f->is_bf) {
        struct type *t = int_kind(f->type);
        int w = f->u.mem->bitwidth;
        if (w < 32 || (w == 32 && !is_unsigned(t)))
            return ty_int;
        if (w == 32)
            return ty_uint;
        return w < 64 ? bf_type(is_unsigned(t), w) : t;
    }
    return promote(n->type);
}

static struct type *arith_type(struct node *a, struct node *b)
{
    struct type *s = is_integer(a->type) ? promoted(a) : a->type;
    struct type *t = is_integer(b->type) ? promoted(b) : b->type;

    return usual_arith(s, t);
}

static uint64_t convert_const(uint64_t v, struct type *from, struct type *to)
{
    from = int_kind(from);
    to = int_kind(to);
    if (is_float(from)) {
        if (is_float(to))
            return fp_conv(fp_fmt(from), fp_fmt(to), v);
        if (to->kind == TY_BOOL)
            return !fp_iszero(fp_fmt(from), v);
        if (type_size(to) < 4)
            return trunc_int(to, fp_to_int(fp_fmt(from), v, 1, 32));
        return trunc_int(to, fp_to_int(fp_fmt(from), v, !is_unsigned(to), (int)type_size(to) * 8));
    }
    if (is_float(to))
        return fp_from_int(fp_fmt(to), v, !is_unsigned(from));
    return trunc_int(to, v);
}

/* Conversion without checks beyond the possible ones. */
struct node *mk_cast(struct node *n, struct type *t)
{
    struct node *r;

    n = rvalue(n);
    t = unqual(t);
    if (is_err(n))
        return n;
    if (t->kind != TY_VOID && (is_complex(t) || is_complex(n->type)))
        return cx_convert(n, t);
    if (n->op == N_NUM && is_scalar(t) && is_scalar(n->type)) {
        r = new_node(N_NUM, t, n->loc);
        r->val = convert_const(n->val, n->type, t);
        return r;
    }
    if (unqual(n->type) == t && !n->lval)
        return n;
    r = new_node(N_CAST, t, n->loc);
    r->a = n;
    return r;
}

static struct node *explicit_cast(struct node *n, struct type *t, loc_t loc)
{
    n = rvalue(n);
    if (is_err(n))
        return n;
    if (t->kind != TY_VOID) {
        if ((is_record(t) && compatible_unq(t, n->type))
            || (is_complex(t) && (is_arith(n->type) || is_complex(n->type)))
            || (is_arith(t) && is_complex(n->type))) {
            /* the first is a harmless extension */
        } else if (!is_scalar(t) || !is_scalar(n->type)) {
            error_at(loc, "cannot cast '%s' to '%s'", type_str(n->type), type_str(t));
            return error_node(loc);
        } else if ((is_float(t) && n->type->kind == TY_PTR)
                   || (t->kind == TY_PTR && is_float(n->type))) {
            error_at(loc, "cannot cast between a pointer and a floating type");
            return error_node(loc);
        }
    }
    return mk_cast(n, t);
}

struct node *cond_value(struct node *e, const char *what)
{
    e = rvalue(e);
    if (is_complex(e->type))
        return cx_truth(e);
    if (!is_err(e) && !is_scalar(e->type)) {
        error_at(e->loc, "%s has the non-scalar type '%s'", what, type_str(e->type));
        return error_node(e->loc);
    }
    return e;
}

/* ---- folding ---------------------------------------------------------- */

static int less(int uns, uint64_t a, uint64_t b)
{
    const uint64_t top = (uint64_t)1 << 63;

    return uns ? a < b : (a ^ top) < (b ^ top);
}

static uint64_t divide(int uns, int want_rem, uint64_t a, uint64_t b)
{
    int na = 0, nb = 0;
    uint64_t r;

    if (!uns) {
        na = (int)(a >> 63);
        nb = (int)(b >> 63);
        if (na)
            a = 0 - a;
        if (nb)
            b = 0 - b;
    }
    r = want_rem ? a % b : a / b;
    if (want_rem ? na : na ^ nb)
        r = 0 - r;
    return r;
}

/* Operands already converted to t; returns 0 if the operation is undefined. */
static int fold_int(int op, struct type *t, uint64_t a, uint64_t b, uint64_t *r)
{
    int uns = t->kind == TY_PTR || is_unsigned(t), bits = (int)type_size(t) * 8;

    switch (op) {
    case N_ADD: *r = a + b; break;
    case N_SUB: *r = a - b; break;
    case N_MUL: *r = a * b; break;
    case N_DIV: case N_MOD:
        if (b == 0)
            return 0;
        *r = divide(uns, op == N_MOD, a, b);
        break;
    case N_AND: *r = a & b; break;
    case N_OR: *r = a | b; break;
    case N_XOR: *r = a ^ b; break;
    case N_SHL:
        if (b >= (uint64_t)bits)
            return 0;
        *r = a << b;
        break;
    case N_SHR:
        if (b >= (uint64_t)bits)
            return 0;
        *r = a >> b;
        if (!uns && (a >> 63) && b > 0)
            *r |= ~(uint64_t)0 << (64 - b);
        break;
    case N_EQ: *r = a == b; return 1;
    case N_NE: *r = a != b; return 1;
    case N_LT: *r = (uint64_t)less(uns, a, b); return 1;
    case N_GT: *r = (uint64_t)less(uns, b, a); return 1;
    case N_LE: *r = (uint64_t)!less(uns, b, a); return 1;
    case N_GE: *r = (uint64_t)!less(uns, a, b); return 1;
    default: return 0;
    }
    *r = trunc_int(t, *r);
    return 1;
}

static int fold_fp(int op, struct type *t, uint64_t a, uint64_t b, uint64_t *r)
{
    int f = fp_fmt(t), c;

    switch (op) {
    case N_ADD: *r = fp_add(f, a, b); return 1;
    case N_SUB: *r = fp_sub(f, a, b); return 1;
    case N_MUL: *r = fp_mul(f, a, b); return 1;
    case N_DIV: *r = fp_div(f, a, b); return 1;
    default: break;
    }
    c = fp_cmp(f, a, b);
    switch (op) {
    case N_EQ: *r = c == 0; return 1;
    case N_NE: *r = c != 0; return 1;
    case N_LT: *r = c == -1; return 1;
    case N_GT: *r = c == 1; return 1;
    case N_LE: *r = c == -1 || c == 0; return 1;
    case N_GE: *r = c == 1 || c == 0; return 1;
    default: return 0;
    }
}

/* ---- operators -------------------------------------------------------- */

/* Operands already converted to the operation's type; t is the result type. */
struct node *raw_binary(int op, struct type *t, struct node *a, struct node *b, loc_t loc)
{
    struct node *n;
    uint64_t r = 0;

    if (a->op == N_NUM && b->op == N_NUM) {
        int ok = is_float(a->type) ? fold_fp(op, a->type, a->val, b->val, &r)
                                   : fold_int(op, a->type, a->val, b->val, &r);
        if (ok) {
            n = new_node(N_NUM, t, loc);
            n->val = r;
            return n;
        }
        if ((op == N_DIV || op == N_MOD) && !is_float(t))
            warn_at(loc, "division by zero");
    }
    n = new_node(op, t, loc);
    n->a = a;
    n->b = b;
    if (t->prec) {                      /* compute in 64 bits, then wrap */
        n->type = is_unsigned(t) ? ty_ullong : ty_llong;
        n = mk_cast(n, t);
    }
    return n;
}

static struct node *bad_operands(const char *what, struct node *a, struct node *b, loc_t loc)
{
    error_at(loc, "invalid operands to %s ('%s' and '%s')", what, type_str(a->type),
             type_str(b->type));
    return error_node(loc);
}

static struct type *pointee_checked(struct type *p, loc_t loc)
{
    struct type *t = p->base;

    if (t->kind != TY_VOID && t->kind != TY_FUNC && !is_complete(t))
        error_at(loc, "arithmetic on a pointer to the incomplete type '%s'", type_str(t));
    return t;
}

static struct node *scale(struct node *i, struct type *elem, loc_t loc)
{
    struct node *size = mk_sizeof(elem, loc);

    if (int_kind(i->type)->kind >= TY_LLONG)
        i = mk_cast(i, ty_uint);
    else
        i = mk_cast(mk_cast(i, promoted(i)), ty_uint);
    if (size->op == N_NUM && size->val == 1)
        return i;
    return raw_binary(N_MUL, ty_uint, i, size, loc);
}

static struct node *mk_add_ptr(int op, struct node *p, struct node *i, loc_t loc)
{
    return raw_binary(op, unqual(p->type), p, scale(i, pointee_checked(p->type, loc), loc), loc);
}

static struct node *compare(int op, struct node *a, struct node *b, loc_t loc)
{
    struct type *t;

    if (is_arith(a->type) && is_arith(b->type)) {
        t = arith_type(a, b);
    } else if (a->type->kind == TY_PTR && b->type->kind == TY_PTR) {
        t = ty_voidp;
        if (!compatible_unq(a->type->base, b->type->base) && a->type->base->kind != TY_VOID
            && b->type->base->kind != TY_VOID)
            warn_at(loc, "comparison of distinct pointer types '%s' and '%s'", type_str(a->type),
                    type_str(b->type));
    } else if ((a->type->kind == TY_PTR && is_integer(b->type))
               || (b->type->kind == TY_PTR && is_integer(a->type))) {
        t = ty_voidp;
        if (!is_null_const(a) && !is_null_const(b))
            warn_at(loc, "comparison between a pointer and an integer");
    } else {
        return bad_operands("comparison", a, b, loc);
    }
    a = mk_cast(a, t);
    b = mk_cast(b, t);
    return raw_binary(op, ty_int, a, b, loc);
}

struct node *mk_binary(int op, struct node *a, struct node *b, loc_t loc)
{
    struct type *t;

    a = rvalue(a);
    b = rvalue(b);
    if (is_err(a) || is_err(b))
        return error_node(loc);
    if (is_complex(a->type) || is_complex(b->type))
        return cx_binary(op, a, b, loc);
    switch (op) {
    case N_ADD:
        if (a->type->kind == TY_PTR && is_integer(b->type))
            return mk_add_ptr(op, a, b, loc);
        if (b->type->kind == TY_PTR && is_integer(a->type))
            return mk_add_ptr(op, b, a, loc);
        break;
    case N_SUB:
        if (a->type->kind == TY_PTR && is_integer(b->type))
            return mk_add_ptr(op, a, b, loc);
        if (a->type->kind == TY_PTR && b->type->kind == TY_PTR) {
            struct node *size;
            if (!compatible_unq(a->type->base, b->type->base)) {
                error_at(loc, "subtraction of incompatible pointers");
                return error_node(loc);
            }
            size = mk_sizeof(pointee_checked(a->type, loc), loc);
            a = raw_binary(N_SUB, ty_int, mk_cast(a, ty_int), mk_cast(b, ty_int), loc);
            if (size->op == N_NUM && size->val <= 1)
                return a;
            return raw_binary(N_DIV, ty_int, a, mk_cast(size, ty_int), loc);
        }
        break;
    case N_EQ: case N_NE: case N_LT: case N_LE: case N_GT: case N_GE:
        return compare(op, a, b, loc);
    case N_SHL: case N_SHR:
        if (!is_integer(a->type) || !is_integer(b->type))
            return bad_operands("shift", a, b, loc);
        t = promoted(a);
        a = mk_cast(a, t);
        b = mk_cast(b, promoted(b));
        b = mk_cast(b, ty_uint);        /* larger counts are undefined anyway */
        return raw_binary(op, t, a, b, loc);
    default:
        break;
    }
    if (!is_arith(a->type) || !is_arith(b->type)
        || ((op == N_MOD || op == N_AND || op == N_OR || op == N_XOR)
            && !(is_integer(a->type) && is_integer(b->type))))
        return bad_operands("binary operator", a, b, loc);
    t = arith_type(a, b);
    a = mk_cast(a, t);
    b = mk_cast(b, t);
    return raw_binary(op, t, a, b, loc);
}

static struct node *mk_logical(int op, struct node *a, struct node *b, loc_t loc)
{
    struct node *n;

    a = cond_value(a, "operand");
    b = cond_value(b, "operand");
    if (is_err(a) || is_err(b))
        return error_node(loc);
    if (a->op == N_NUM) {
        int v = const_nonzero(a);
        if (op == N_LAND ? !v : v)
            return mk_num(ty_int, op == N_LOR, loc);
        if (b->op == N_NUM)
            return mk_num(ty_int, (uint64_t)const_nonzero(b), loc);
    }
    n = new_node(op, ty_int, loc);
    n->a = a;
    n->b = b;
    return n;
}

struct node *mk_unary(int op, struct node *a, loc_t loc)
{
    struct node *n;
    struct type *t;

    a = rvalue(a);
    if (is_err(a))
        return a;
    if (op == N_LNOT) {
        a = cond_value(a, "operand of '!'");
        if (is_err(a))
            return a;
        if (a->op == N_NUM)
            return mk_num(ty_int, (uint64_t)!const_nonzero(a), loc);
        n = new_node(op, ty_int, loc);
        n->a = a;
        return n;
    }
    if (is_complex(a->type))
        return cx_unary(op, a, loc);
    if (!is_arith(a->type) || (op == N_BITNOT && !is_integer(a->type))) {
        error_at(loc, "invalid operand of type '%s' to a unary operator", type_str(a->type));
        return error_node(loc);
    }
    t = is_integer(a->type) ? promoted(a) : unqual(a->type);
    a = mk_cast(a, t);
    if (op == N_ADD)
        return a;
    if (a->op == N_NUM) {
        if (is_float(t)) {
            n = new_node(N_NUM, t, loc);
            n->val = fp_neg(fp_fmt(t), a->val);
            return n;
        }
        return mk_num(t, op == N_NEG ? 0 - a->val : ~a->val, loc);
    }
    n = new_node(op, t, loc);
    n->a = a;
    if (t->prec) {
        n->type = is_unsigned(t) ? ty_ullong : ty_llong;
        n = mk_cast(n, t);
    }
    return n;
}

struct node *mk_deref(struct node *a, loc_t loc)
{
    struct node *n;

    a = rvalue(a);
    if (is_err(a))
        return a;
    if (a->type->kind != TY_PTR) {
        error_at(loc, "dereference of the non-pointer type '%s'", type_str(a->type));
        return error_node(loc);
    }
    if (a->op == N_ADDR && a->a->type == a->type->base)
        return a->a;
    n = new_node(N_DEREF, a->type->base, loc);
    n->a = a;
    n->lval = a->type->base->kind != TY_FUNC;
    return n;
}

struct node *mk_addr(struct node *a, loc_t loc)
{
    struct node *n, *p;
    uint32_t off = 0;

    if (is_err(a))
        return a;
    if (a->op == N_MEMBER && a->is_bf) {
        error_at(loc, "address of a bit-field");
        return error_node(loc);
    }
    if (!a->lval && a->type->kind != TY_FUNC) {
        error_at(loc, "address of something that is not an object");
        return error_node(loc);
    }
    if (a->op == N_DEREF)
        return mk_cast(a->a, ptr_to(a->type));
    /* &((T *)constant)->member is a constant */
    for (p = a; p->op == N_MEMBER; p = p->a)
        off += p->v.off;
    if (p->op == N_DEREF && p->a->op == N_NUM)
        return mk_num(ptr_to(a->type), p->a->val + off, loc);
    if (p->op == N_VAR)
        p->u.sym->addr_taken = 1;
    n = new_node(N_ADDR, ptr_to(a->type), loc);
    n->a = a;
    return n;
}

struct node *mk_member(struct node *a, struct member *m, uint32_t off, struct type *t, loc_t loc)
{
    struct node *n = new_node(N_MEMBER, qualify(t, a->type->quals), loc);

    n->a = a;
    n->u.mem = m;
    n->v.off = off;
    n->lval = a->lval;
    n->is_bf = m->is_bf;
    return n;
}

static struct node *member_access(struct node *a, struct name *name, loc_t loc)
{
    struct member *m;
    uint32_t off = 0;

    if (is_err(a))
        return a;
    if (!is_record(a->type)) {
        error_at(loc, "request for member '%s' in something of type '%s'", name->text,
                 type_str(a->type));
        return error_node(loc);
    }
    if (!a->type->rec->complete) {
        error_at(loc, "use of the incomplete type '%s'", type_str(a->type));
        return error_node(loc);
    }
    m = find_member(a->type, name, &off);
    if (!m) {
        error_at(loc, "'%s' has no member named '%s'", type_str(a->type), name->text);
        return error_node(loc);
    }
    return mk_member(a, m, off, m->type, loc);
}

struct node *mk_sizeof(struct type *t, loc_t loc)
{
    if (t->kind == TY_FUNC || t->kind == TY_VOID)
        return mk_num(ty_uint, 1, loc);
    if (!is_vla(t)) {
        if (!is_complete(t)) {
            error_at(loc, "sizeof the incomplete type '%s'", type_str(t));
            return mk_num(ty_uint, 1, loc);
        }
        return mk_num(ty_uint, type_size(t), loc);
    }
    if (t->vla_size)
        return mk_cast(mk_var(t->vla_size, loc), ty_uint);
    if (t->is_vla) {
        if (!t->vla_len) {
            error_at(loc, "[*] is only allowed in a prototype");
            return mk_num(ty_uint, 1, loc);
        }
        return mk_binary(N_MUL, t->vla_len, mk_sizeof(t->base, loc), loc);
    }
    return mk_binary(N_MUL, mk_num(ty_uint, t->len, loc), mk_sizeof(t->base, loc), loc);
}

/* ---- assignment ------------------------------------------------------- */

struct node *convert_assign(struct node *e, struct type *t, const char *what, loc_t loc)
{
    struct type *s;

    e = rvalue(e);
    if (is_err(e))
        return e;
    t = unqual(t);
    s = unqual(e->type);
    if (is_arith(t) && is_arith(s))
        return mk_cast(e, t);
    if ((is_complex(t) && (is_arith(s) || is_complex(s))) || (is_arith(t) && is_complex(s)))
        return mk_cast(e, t);
    if (is_record(t) && compatible_unq(t, s))
        return e;
    if (t->kind == TY_BOOL && s->kind == TY_PTR)
        return mk_cast(e, t);
    if (t->kind == TY_PTR && s->kind == TY_PTR) {
        struct type *a = t->base, *b = s->base;
        if (!is_null_const(e)) {
            if (a->kind != TY_VOID && b->kind != TY_VOID && !compatible_unq(a, b))
                warn_at(loc, "incompatible pointer types in %s ('%s' from '%s')", what,
                        type_str(t), type_str(s));
            else if ((a->quals | b->quals) != a->quals)
                warn_at(loc, "%s discards qualifiers of the pointed-to type", what);
        }
        return mk_cast(e, t);
    }
    if (t->kind == TY_PTR && is_integer(s)) {
        if (!is_null_const(e))
            warn_at(loc, "%s makes a pointer from an integer", what);
        return mk_cast(e, t);
    }
    if (is_integer(t) && s->kind == TY_PTR) {
        warn_at(loc, "%s makes an integer from a pointer", what);
        return mk_cast(e, t);
    }
    error_at(loc, "incompatible types in %s ('%s' from '%s')", what, type_str(t), type_str(s));
    return error_node(loc);
}

static int has_const_member(struct type *t)
{
    struct member *m;

    if (t->quals & Q_CONST)
        return 1;
    if (t->kind == TY_ARRAY)
        return has_const_member(t->base);
    if (is_record(t))
        for (m = t->rec->members; m; m = m->next)
            if (has_const_member(m->type))
                return 1;
    return 0;
}

static int check_modifiable(struct node *a, loc_t loc)
{
    if (is_err(a))
        return 0;
    if (!a->lval || a->type->kind == TY_ARRAY || a->type->kind == TY_FUNC) {
        error_at(loc, "the left operand cannot be assigned to");
        return 0;
    }
    if (!is_complete(a->type)) {
        error_at(loc, "assignment to an object of incomplete type");
        return 0;
    }
    if (has_const_member(a->type)) {
        error_at(loc, "assignment to a read-only object");
        return 0;
    }
    return 1;
}

struct node *mk_assign(struct node *a, struct node *b, loc_t loc)
{
    struct node *n;

    if (!check_modifiable(a, loc))
        return error_node(loc);
    b = convert_assign(b, a->type, "assignment", loc);
    if (is_err(b))
        return b;
    n = new_node(N_ASSIGN, unqual(a->type), loc);
    n->a = a;
    n->b = b;
    return n;
}

static struct node *compound_assign(int nodeop, int op, struct node *a, struct node *b, loc_t loc)
{
    struct node *n;
    struct type *t;

    if (!check_modifiable(a, loc))
        return error_node(loc);
    b = rvalue(b);
    if (is_err(b))
        return b;
    if (is_complex(a->type) || is_complex(b->type))
        return cx_compound(nodeop, op, a, b, loc);
    if (a->type->kind == TY_PTR && (op == N_ADD || op == N_SUB) && is_integer(b->type)) {
        t = unqual(a->type);
        b = scale(b, pointee_checked(t, loc), loc);
    } else if (op == N_SHL || op == N_SHR) {
        if (!is_integer(a->type) || !is_integer(b->type))
            return bad_operands("shift", a, b, loc);
        t = promoted(a);
        b = mk_cast(mk_cast(b, promoted(b)), ty_uint);
    } else {
        if (!is_arith(a->type) || !is_arith(b->type)
            || ((op == N_MOD || op == N_AND || op == N_OR || op == N_XOR)
                && !(is_integer(a->type) && is_integer(b->type))))
            return bad_operands("assignment operator", a, b, loc);
        t = arith_type(a, b);
        b = mk_cast(b, t);
    }
    n = new_node(nodeop, unqual(a->type), loc);
    n->a = a;
    n->b = b;
    n->val = (uint64_t)op;
    n->optype = t;
    return n;
}

struct node *mk_comma(struct node *a, struct node *b, loc_t loc)
{
    struct node *n;

    a = rvalue(a);
    b = rvalue(b);
    if (is_err(a) || is_err(b))
        return error_node(loc);
    n = new_node(N_COMMA, unqual(b->type), loc);
    n->a = a;
    n->b = b;
    return n;
}

static struct type *pointer_cond_type(struct node *b, struct node *c, loc_t loc)
{
    struct type *s = b->type->base, *t = c->type->base, *r;

    if (is_null_const(c))
        return unqual(b->type);
    if (is_null_const(b))
        return unqual(c->type);
    if (s->kind == TY_VOID || t->kind == TY_VOID) {
        r = ty_void;
    } else {
        if (!compatible_unq(s, t))
            warn_at(loc, "pointer types '%s' and '%s' differ in a conditional expression",
                    type_str(b->type), type_str(c->type));
        r = composite(unqual(s), unqual(t));
    }
    return ptr_to(qualify(r, s->quals | t->quals));
}

struct node *mk_cond(struct node *a, struct node *b, struct node *c, loc_t loc)
{
    struct node *n;
    struct type *t;

    a = cond_value(a, "condition");
    b = rvalue(b);
    c = rvalue(c);
    if (is_err(a) || is_err(b) || is_err(c))
        return error_node(loc);
    if (is_arith(b->type) && is_arith(c->type)) {
        t = arith_type(b, c);
    } else if ((is_complex(b->type) && (is_complex(c->type) || is_arith(c->type)))
               || (is_complex(c->type) && is_arith(b->type))) {
        t = complex_of(usual_arith(is_complex(b->type) ? b->type->base : b->type,
                                   is_complex(c->type) ? c->type->base : c->type));
    } else if (b->type->kind == TY_VOID || c->type->kind == TY_VOID) {
        t = ty_void;
    } else if (is_record(b->type) && compatible_unq(b->type, c->type)) {
        t = unqual(b->type);
    } else if (b->type->kind == TY_PTR && c->type->kind == TY_PTR) {
        t = pointer_cond_type(b, c, loc);
    } else if (b->type->kind == TY_PTR && is_integer(c->type)) {
        t = unqual(b->type);
        if (!is_null_const(c))
            warn_at(loc, "pointer and integer in a conditional expression");
    } else if (c->type->kind == TY_PTR && is_integer(b->type)) {
        t = unqual(c->type);
        if (!is_null_const(b))
            warn_at(loc, "pointer and integer in a conditional expression");
    } else {
        return bad_operands("conditional operator", b, c, loc);
    }
    if (!is_record(t)) {
        b = mk_cast(b, t);
        c = mk_cast(c, t);
    }
    if (a->op == N_NUM) {
        n = const_nonzero(a) ? b : c;
        return n->lval ? mk_cast(n, t) : n;
    }
    n = new_node(N_COND, t, loc);
    n->a = a;
    n->b = b;
    n->c = c;
    return n;
}

/* ---- primary expressions ---------------------------------------------- */

struct symbol *string_symbol(struct token *t)
{
    struct buf b;
    struct name *key;
    struct symbol *s;
    uint32_t size = type_size(t->type), bytes = (t->len + 1) * size;

    b.p = NULL;
    b.len = b.cap = 0;
    buf_putc(&b, (int)size);            /* no identifier starts with this byte */
    buf_mem(&b, t->str, t->len * size);
    key = intern((const char *)b.p, b.len);
    if (!key->ext) {
        s = anon_static(array_of(t->type, t->len + 1, 1), ".LC");
        s->is_string = 1;
        s->init = NEW(&perm, struct data);
        /* the interned copy is zero-terminated by one byte only */
        s->init->bytes = arena_alloc(&perm, bytes);
        memcpy(s->init->bytes, t->str, t->len * size);
        s->init->len = s->init->cap = bytes;
        key->ext = s;
    }
    free(b.p);
    return key->ext;
}

static struct node *func_name(loc_t loc)
{
    struct token t;

    memset(&t, 0, sizeof t);
    t.type = qualify(ty_char, Q_CONST);
    t.str = (unsigned char *)(cur_func ? cur_func->name->text : "");
    t.len = cur_func ? (uint32_t)cur_func->name->len : 0;
    return mk_var(string_symbol(&t), loc);
}

int has_effects(struct node *n)
{
    switch (n->op) {
    case N_NUM: case N_VAR:
        return 0;
    case N_CAST: case N_NEG: case N_BITNOT: case N_LNOT:
        return has_effects(n->a);
    case N_ADD: case N_SUB: case N_MUL: case N_DIV: case N_MOD: case N_AND: case N_OR: case N_XOR:
    case N_SHL: case N_SHR: case N_CPLX:
        return has_effects(n->a) || has_effects(n->b);
    default:
        return 1;
    }
}

static struct node *va_operand(void)
{
    loc_t loc = tok.loc;
    struct node *e = assign_expr();

    if (!is_err(e) && (e->type->kind != TY_PTR || !e->lval)) {
        error_at(loc, "expected an object of type va_list");
        return error_node(loc);
    }
    return e;
}

static struct node *va_expr(int kind, loc_t loc)
{
    struct node *n, *a, *b;

    next();
    expect('(', "'('");
    a = va_operand();
    switch (kind) {
    case K_VA_START:
        if (accept_tok(',')) {
            b = assign_expr();
            (void)b;
        }
        if (!cur_func || !cur_func->type->variadic)
            error_at(loc, "va_start in a function without variable arguments");
        n = new_node(N_VA_START, ty_void, loc);
        n->a = a;
        break;
    case K_VA_COPY:
        expect(',', "','");
        b = assign_expr();
        n = is_err(a) || is_err(b) ? error_node(loc) : mk_cast(mk_assign(a, b, loc), ty_void);
        break;
    case K_VA_ARG: {
        struct type *t;
        expect(',', "','");
        t = type_name_parse();
        if (!is_complete(t) || t->kind == TY_FUNC || t->kind == TY_ARRAY) {
            error_at(loc, "invalid type in va_arg");
            t = ty_int;
        }
        if (is_integer(t) ? promote(t) != int_kind(t) : t->kind == TY_FLOAT)
            warn_at(loc, "'%s' is promoted when passed through '...'", type_str(t));
        n = new_node(N_VA_ARG, unqual(t), loc);
        n->a = a;
        break;
    }
    default:
        n = mk_cast(is_err(a) ? a : mk_addr(a, loc), ty_void);   /* for side effects */
        break;
    }
    expect(')', "')'");
    return n;
}

static struct node *offsetof_expr(loc_t loc)
{
    struct node *n;
    struct type *t;

    next();
    expect('(', "'('");
    t = type_name_parse();
    expect(',', "','");
    n = mk_deref(mk_num(ptr_to(t), 0, loc), loc);
    for (;;) {
        struct name *m = tok.name;
        if (!m)
            fatal_at(tok.loc, "expected a member name");
        next();
        n = member_access(n, m, loc);
        while (accept_tok('[')) {
            n = mk_deref(mk_binary(N_ADD, n, expr(), loc), loc);
            expect(']', "']'");
        }
        if (!accept_tok('.'))
            break;
    }
    expect(')', "')'");
    return mk_cast(mk_addr(n, loc), ty_uint);
}

static struct node *identifier(void)
{
    struct name *n = tok.name;
    struct symbol *s = n->sym;
    loc_t loc = tok.loc;
    struct node *r;

    if (!s || s->scope == 0) {
        if (peek()->kind == '(' && (!s || strncmp(n->text, "__builtin_", 10) == 0)) {
            r = builtin_call(n, loc);
            if (r)
                return r;
        }
        if (strcmp(n->text, "__func__") == 0 || strcmp(n->text, "__FUNCTION__") == 0
            || strcmp(n->text, "__PRETTY_FUNCTION__") == 0) {
            next();
            return func_name(loc);
        }
    }
    next();
    if (!s) {
        if (tok.kind != '(') {
            error_at(loc, "'%s' is not declared", n->text);
            return error_node(loc);
        }
        warn_at(loc, "implicit declaration of function '%s'", n->text);
        return mk_var(implicit_function(n, loc), loc);
    }
    switch (s->kind) {
    case SYM_ENUMCON:
        return mk_num(s->type, s->val, loc);
    case SYM_TYPEDEF:
        fatal_at(loc, "unexpected type name '%s'", n->text);
        return NULL;
    default:
        return mk_var(s, loc);
    }
}

static struct node *types_compatible_expr(loc_t loc)
{
    struct type *a, *b;

    next();
    expect('(', "'('");
    a = type_name_parse();
    expect(',', "','");
    b = type_name_parse();
    expect(')', "')'");
    return mk_num(ty_int, (uint64_t)compatible_unq(a, b), loc);
}

static struct node *choose_expr(loc_t loc)
{
    struct node *a, *b;
    uint64_t v;

    next();
    expect('(', "'('");
    v = const_int("condition", NULL);
    expect(',', "','");
    a = assign_expr();
    expect(',', "','");
    b = assign_expr();
    expect(')', "')'");
    (void)loc;
    return v ? a : b;
}

/* C11 _Generic: the control expression is typed after lvalue conversion. */
static struct node *generic_expr(loc_t loc)
{
    struct type *ct, *t;
    struct node *e, *match = NULL, *other = NULL;

    next();
    expect('(', "'('");
    ct = unqual(rvalue(assign_expr())->type);
    while (tok.kind == ',') {
        next();
        t = NULL;
        if (tok.kind == K_DEFAULT)
            next();
        else
            t = type_name_parse();
        expect(':', "':'");
        e = assign_expr();
        if (!t)
            other = e;
        else if (compatible(t, ct) && !match)
            match = e;
    }
    expect(')', "')'");
    if (!match)
        match = other;
    if (!match) {
        error_at(loc, "no _Generic association for type '%s'", type_str(ct));
        return error_node(loc);
    }
    return match;
}

static struct node *primary_expr(void)
{
    struct node *n;
    loc_t loc = tok.loc;

    switch (tok.kind) {
    case T_IDENT:
        return identifier();
    case T_INTCON:
        n = mk_num(tok.type, tok.val, loc);
        if (tok.imag)
            n = cx_make(mk_num(tok.type, 0, loc), n, loc);
        next();
        return n;
    case T_FLTCON:
        n = new_node(N_NUM, tok.type, loc);
        n->val = tok.val;
        if (tok.imag)
            n = cx_make(mk_num(tok.type, 0, loc), n, loc);
        next();
        return n;
    case T_STRING:
        n = mk_var(string_symbol(&tok), loc);
        next();
        return n;
    case '(':
        next();
        if (tok.kind == '{') {
            struct type *t;
            struct stmt *s;
            if (!cur_func)
                fatal_at(loc, "statement expression outside a function");
            s = stmt_expr_body(&t);
            n = new_node(N_STMTEXPR, unqual(t), loc);
            n->v.stmt = s;
        } else {
            n = expr();
        }
        expect(')', "')'");
        n->paren = 1;
        return n;
    case K_VA_START: case K_VA_ARG: case K_VA_END: case K_VA_COPY:
        return va_expr(tok.kind, loc);
    case K_OFFSETOF:
        return offsetof_expr(loc);
    case K_TYPES_COMPATIBLE:
        return types_compatible_expr(loc);
    case K_CHOOSE_EXPR:
        return choose_expr(loc);
    case K_GENERIC:
        return generic_expr(loc);
    case K_EXTENSION:
        next();
        return cast_expr();
    default:
        fatal_at(loc, "expected an expression before '%s'", tok_text(&tok));
        return NULL;
    }
}

static struct node *compound_literal(struct type *t, loc_t loc)         /* at '{' */
{
    struct node *n;
    struct symbol *s;
    struct inititem *items;
    uint32_t extra = 0;

    if (t->kind == TY_FUNC || t->kind == TY_VOID || is_vla(t)) {
        error_at(loc, "invalid type for a compound literal");
        t = ty_int;
    }
    items = parse_initializer(&t, &extra);
    if (!is_complete(t)) {
        error_at(loc, "compound literal has an incomplete type");
        return error_node(loc);
    }
    if (!cur_func) {
        s = anon_static(t, ".LCL");
        if (nerrors == 0)
            s->init = static_data(items, type_size(t) + extra);
        return mk_var(s, loc);
    }
    s = new_local(NULL, t, loc);
    n = new_node(N_COMPLIT, t, loc);
    n->u.sym = s;
    n->v.init = items;
    n->lval = 1;
    return n;
}

struct node *mk_call(struct node *f, struct arg *args, loc_t loc)
{
    struct node *n;
    struct type *ft;
    struct param *p;
    struct arg *a;
    int i = 1;

    f = rvalue(f);
    if (is_err(f))
        return f;
    if (f->type->kind != TY_PTR || f->type->base->kind != TY_FUNC) {
        error_at(loc, "called object of type '%s' is not a function", type_str(f->type));
        return error_node(loc);
    }
    ft = f->type->base;
    for (p = ft->oldstyle ? NULL : ft->params, a = args; a; a = a->next, i++) {
        if (is_err(a->e))
            return error_node(loc);
        if (p) {
            a->e = convert_assign(a->e, p->type, "argument passing", a->e->loc);
            if (is_err(a->e))
                return a->e;
            p = p->next;
            continue;
        }
        if (!ft->oldstyle && !ft->variadic) {
            error_at(loc, "too many arguments in a call");
            return error_node(loc);
        }
        a->e = rvalue(a->e);
        if (is_integer(a->e->type))
            a->e = mk_cast(a->e, promoted(a->e));
        else if (a->e->type->kind == TY_FLOAT)
            a->e = mk_cast(a->e, ty_double);
        else if (!is_complete(a->e->type)) {
            error_at(a->e->loc, "argument %d has the incomplete type '%s'", i,
                     type_str(a->e->type));
            return error_node(loc);
        }
    }
    if (p) {
        error_at(loc, "too few arguments in a call");
        return error_node(loc);
    }
    if (ft->base->kind != TY_VOID && !is_complete(ft->base)) {
        error_at(loc, "call returns an incomplete type");
        return error_node(loc);
    }
    n = new_node(N_CALL, unqual(ft->base), loc);
    n->a = f;
    n->u.args = args;
    return n;
}

struct arg *parse_args(void)            /* after '(' */
{
    struct arg *head = NULL, **tail = &head;

    if (tok.kind != ')') {
        do {
            struct arg *a = NEW(&fnmem, struct arg);
            a->e = rvalue(assign_expr());
            *tail = a;
            tail = &a->next;
        } while (accept_tok(','));
    }
    expect(')', "')'");
    return head;
}

static struct node *postfix_ops(struct node *n)
{
    for (;;) {
        loc_t loc = tok.loc;
        switch (tok.kind) {
        case '[': {
            struct node *i;
            next();
            i = expr();
            expect(']', "']'");
            n = mk_binary(N_ADD, n, i, loc);
            if (!is_err(n) && n->type->kind != TY_PTR) {
                error_at(loc, "subscripted value is not an array or a pointer");
                n = error_node(loc);
            }
            n = mk_deref(n, loc);
            break;
        }
        case '(':
            next();
            n = mk_call(n, parse_args(), loc);
            break;
        case '.': case T_ARROW: {
            int arrow = tok.kind == T_ARROW;
            next();
            if (!tok.name)
                fatal_at(tok.loc, "expected a member name before '%s'", tok_text(&tok));
            if (arrow)
                n = mk_deref(n, loc);
            n = member_access(n, tok.name, loc);
            next();
            break;
        }
        case T_INC: case T_DEC: {
            int op = tok.kind == T_INC ? N_ADD : N_SUB;
            next();
            n = compound_assign(N_POSTOP, op, n, mk_num(ty_int, 1, loc), loc);
            break;
        }
        default:
            return n;
        }
    }
}

static struct node *sizeof_expr(int want_align, loc_t loc)
{
    struct type *t;

    next();
    if (tok.kind == '(' && starts_type(peek())) {
        next();
        t = type_name_parse();
        expect(')', "')'");
        if (tok.kind == '{')
            t = postfix_ops(compound_literal(t, loc))->type;
    } else {
        struct node *e = unary_expr();
        if (is_err(e))
            return e;
        if (e->op == N_MEMBER && e->is_bf && !want_align) {
            error_at(loc, "sizeof a bit-field");
            return error_node(loc);
        }
        if (want_align && e->op == N_VAR && e->u.sym->align)
            return mk_num(ty_uint, e->u.sym->align, loc);
        t = e->type;
    }
    if (want_align)
        return mk_num(ty_uint, type_align(t), loc);
    return mk_sizeof(t, loc);
}

static struct node *unary_expr(void)
{
    loc_t loc = tok.loc;
    struct node *n;

    switch (tok.kind) {
    case T_INC: case T_DEC: {
        int op = tok.kind == T_INC ? N_ADD : N_SUB;
        next();
        n = unary_expr();
        return compound_assign(N_ASSIGNOP, op, n, mk_num(ty_int, 1, loc), loc);
    }
    case '&':
        next();
        n = cast_expr();
        if (n->op == N_CAST && n->a->op == N_STMTEXPR)
            n = n->a;
        return mk_addr(n, loc);
    case '*':
        next();
        return mk_deref(cast_expr(), loc);
    case '+':
        next();
        return mk_unary(N_ADD, cast_expr(), loc);
    case '-':
        next();
        return mk_unary(N_NEG, cast_expr(), loc);
    case '~':
        next();
        return mk_unary(N_BITNOT, cast_expr(), loc);
    case '!':
        next();
        return mk_unary(N_LNOT, cast_expr(), loc);
    case K_SIZEOF:
        return sizeof_expr(0, loc);
    case K_ALIGNOF:
        return sizeof_expr(1, loc);
    case T_ANDAND:
        fatal_at(loc, "labels as values are not supported");
        return NULL;
    case K_REAL: case K_IMAG:
    {
        int imag = tok.kind == K_IMAG;
        next();
        return cx_part(cast_expr(), imag, loc);
    }
    default:
        return postfix_ops(primary_expr());
    }
}

static struct node *cast_expr1(void)
{
    if (tok.kind == '(' && starts_type(peek())) {
        loc_t loc = tok.loc;
        struct type *t;
        next();
        t = type_name_parse();
        expect(')', "')'");
        if (tok.kind == '{')
            return postfix_ops(compound_literal(t, loc));
        return explicit_cast(cast_expr(), t, loc);
    }
    return unary_expr();
}

static struct node *cast_expr(void)     /* every nested expression comes through here */
{
    struct node *n;

    nest_in(tok.loc);
    n = cast_expr1();
    nest_out();
    return n;
}

/* ---- binary, conditional, assignment ---------------------------------- */

static int binary_op(int kind, int *op)
{
    switch (kind) {
    case T_OROR: *op = N_LOR; return 1;
    case T_ANDAND: *op = N_LAND; return 2;
    case '|': *op = N_OR; return 3;
    case '^': *op = N_XOR; return 4;
    case '&': *op = N_AND; return 5;
    case T_EQ: *op = N_EQ; return 6;
    case T_NE: *op = N_NE; return 6;
    case '<': *op = N_LT; return 7;
    case '>': *op = N_GT; return 7;
    case T_LE: *op = N_LE; return 7;
    case T_GE: *op = N_GE; return 7;
    case T_SHL: *op = N_SHL; return 8;
    case T_SHR: *op = N_SHR; return 8;
    case '+': *op = N_ADD; return 9;
    case '-': *op = N_SUB; return 9;
    case '*': *op = N_MUL; return 10;
    case '/': *op = N_DIV; return 10;
    case '%': *op = N_MOD; return 10;
    default: return 0;
    }
}

static struct node *binary_expr(int min)
{
    struct node *a = cast_expr(), *b;
    int op = 0, prec;

    while ((prec = binary_op(tok.kind, &op)) >= min) {
        loc_t loc = tok.loc;
        int this_op = op;
        next();
        b = binary_expr(prec + 1);
        if (this_op == N_LAND || this_op == N_LOR)
            a = mk_logical(this_op, a, b, loc);
        else
            a = mk_binary(this_op, a, b, loc);
    }
    return a;
}

struct node *cond_expr(void)
{
    struct node *a = binary_expr(1), *b, *c;
    loc_t loc = tok.loc;

    if (!accept_tok('?'))
        return a;
    if (accept_tok(':')) {              /* a ?: c */
        struct node *n;
        struct type *t;
        a = cond_value(a, "condition");
        nest_in(loc);
        c = rvalue(cond_expr());
        nest_out();
        if (is_err(a) || is_err(c))
            return error_node(loc);
        if (a->op == N_NUM)
            return mk_cond(a, a, c, loc);
        t = mk_cond(mk_num(ty_int, 1, loc), a, c, loc)->type;
        n = new_node(N_ELVIS, unqual(t), loc);
        n->a = a;
        n->b = mk_cast(c, t);
        return n;
    }
    nest_in(loc);
    b = expr();
    expect(':', "':'");
    c = cond_expr();
    nest_out();
    return mk_cond(a, b, c, loc);
}

struct node *assign_expr(void)
{
    static const uint8_t ops[] = {
        N_MUL, N_DIV, N_MOD, N_ADD, N_SUB, N_SHL, N_SHR, N_AND, N_XOR, N_OR
    };
    struct node *a = cond_expr(), *b;
    loc_t loc = tok.loc;
    int op = -1;

    if (tok.kind >= T_MULEQ && tok.kind <= T_OREQ)
        op = ops[tok.kind - T_MULEQ];
    else if (tok.kind != '=')
        return a;
    next();
    nest_in(loc);
    b = assign_expr();
    nest_out();
    return op < 0 ? mk_assign(a, b, loc) : compound_assign(N_ASSIGNOP, op, a, b, loc);
}

struct node *expr(void)
{
    struct node *a = assign_expr();

    while (tok.kind == ',') {
        loc_t loc = tok.loc;
        next();
        a = mk_comma(a, assign_expr(), loc);
    }
    return a;
}

uint64_t const_int(const char *what, struct type **t)
{
    loc_t loc = tok.loc;
    struct node *e = rvalue(cond_expr());

    if (e->op != N_NUM || !is_integer(e->type)) {
        if (!is_err(e))
            error_at(loc, "%s is not an integer constant expression", what);
        if (t)
            *t = ty_int;
        return 1;
    }
    if (t)
        *t = e->type;
    return e->val;
}
