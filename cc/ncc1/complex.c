/* _Complex: built on top of the real operators while parsing. A complex value is an
 * aggregate of two parts (irgen treats it like a small record); N_CPLX makes one from
 * its parts. Operands that are used twice are evaluated into hidden variables first. */
#include <string.h>
#include "ncc1.h"

struct type *complex_of(struct type *base)
{
    static struct type *made[TY_NKINDS];
    struct type *t;

    base = int_kind(base);
    t = made[base->kind];
    if (!t) {
        struct member *re = NEW(&perm, struct member), *im = NEW(&perm, struct member);
        t = new_type(TY_COMPLEX);
        t->base = base;
        t->rec = NEW(&perm, struct record);
        t->rec->size = 2 * type_size(base);
        t->rec->align = type_align(base);
        t->align = t->rec->align;
        t->rec->complete = 1;
        t->rec->members = re;
        re->next = im;
        re->type = im->type = base;
        im->off = type_size(base);
        made[base->kind] = t;
    }
    return t;
}

int is_complex(struct type *t)
{
    return t->kind == TY_COMPLEX;
}

struct node *cx_make(struct node *re, struct node *im, loc_t loc)
{
    struct node *n = new_node(N_CPLX, complex_of(re->type), loc);

    n->a = re;
    n->b = im;
    return n;
}

struct node *cx_part(struct node *n, int imag, loc_t loc)
{
    struct member *m;

    if (n->op == N_ERROR)
        return n;
    if (!is_complex(n->type)) {
        if (!is_arith(n->type)) {
            error_at(loc, "invalid operand of type '%s' to a unary operator", type_str(n->type));
            return error_node(loc);
        }
        return imag ? mk_comma(mk_cast(n, ty_void), mk_num(n->type, 0, loc), loc) : n;
    }
    if (n->op == N_CPLX && !has_effects(imag ? n->a : n->b))
        return imag ? n->b : n->a;
    m = n->type->rec->members;
    if (imag)
        m = m->next;
    return mk_member(n, m, m->off, m->type, loc);
}

static struct node *then(struct node *a, struct node *b, loc_t loc)
{
    return a ? mk_comma(a, b, loc) : b;
}

/* A hidden variable holding the value of n; *pre gets the assignment. */
static struct node *hold(struct node *n, struct node **pre, loc_t loc)
{
    struct node *v = mk_var(new_local(NULL, unqual(n->type), loc), loc);

    *pre = then(*pre, mk_assign(v, n, loc), loc);
    return v;
}

/* Splits an operand into parts of type base; *im is NULL if the operand is real. */
static void parts(struct node *n, struct type *base, struct node **pre, struct node **re,
                  struct node **im, loc_t loc)
{
    if (!is_complex(n->type)) {
        *re = mk_cast(n, base);
        *im = NULL;
        if ((*re)->op != N_NUM)
            *re = hold(*re, pre, loc);
        return;
    }
    if (n->op == N_CPLX) {
        *re = mk_cast(n->a, base);
        *im = mk_cast(n->b, base);
        if ((*re)->op != N_NUM)
            *re = hold(*re, pre, loc);
        if ((*im)->op != N_NUM)
            *im = hold(*im, pre, loc);
        return;
    }
    n = hold(n, pre, loc);
    *re = mk_cast(cx_part(n, 0, loc), base);
    *im = mk_cast(cx_part(n, 1, loc), base);
}

struct node *cx_truth(struct node *n)
{
    struct node *pre = NULL, *re, *im, *zero = mk_num(ty_int, 0, n->loc);
    loc_t loc = n->loc;

    parts(n, n->type->base, &pre, &re, &im, loc);
    re = mk_binary(N_NE, re, zero, loc);
    im = mk_binary(N_NE, im, zero, loc);
    return then(pre, mk_binary(N_OR, re, im, loc), loc);
}

/* Conversions to, from and between complex types (not to void). */
struct node *cx_convert(struct node *n, struct type *t)
{
    struct node *pre = NULL, *re, *im;
    loc_t loc = n->loc;

    if (unqual(n->type) == unqual(t))
        return n;
    if (!is_complex(t)) {
        if (t->kind == TY_BOOL)
            return cx_truth(n);
        return mk_cast(cx_part(n, 0, loc), t);
    }
    if (!is_complex(n->type)) {
        re = mk_cast(n, t->base);
        return cx_make(re, mk_num(t->base, 0, loc), loc);
    }
    parts(n, t->base, &pre, &re, &im, loc);
    return then(pre, cx_make(re, im, loc), loc);
}

static struct node *neg(struct node *n)
{
    return mk_unary(N_NEG, n, n->loc);
}

struct node *cx_unary(int op, struct node *a, loc_t loc)        /* + - and ~ (conjugate) */
{
    struct node *pre = NULL, *re, *im;

    if (op == N_ADD)
        return a;
    parts(a, a->type->base, &pre, &re, &im, loc);
    if (op == N_NEG)
        re = neg(re);
    return then(pre, cx_make(mk_cast(re, a->type->base), mk_cast(neg(im), a->type->base), loc), loc);
}

/* (a + bi) / (c + di) for floating types, scaled so that c*c + d*d cannot overflow. */
static struct node *divide(struct node *a, struct node *b, struct node *c, struct node *d,
                           struct node **pre, loc_t loc)
{
    struct type *t = c->type;
    struct node *zero = mk_num(t, 0, loc), *less, *r, *den, *re[2], *im[2];
    int k;
#define ABS(x) mk_cond(mk_binary(N_LT, x, zero, loc), neg(x), x, loc)
#define MUL(x, y) mk_binary(N_MUL, x, y, loc)
#define ADD(x, y) mk_binary(N_ADD, x, y, loc)
#define SUB(x, y) mk_binary(N_SUB, x, y, loc)

    less = ABS(c);
    r = ABS(d);
    less = hold(mk_binary(N_LT, less, r, loc), pre, loc);
    r = mk_binary(N_DIV, mk_cond(less, c, d, loc), mk_cond(less, d, c, loc), loc);
    r = hold(r, pre, loc);
    den = hold(mk_cond(less, ADD(MUL(c, r), d), ADD(MUL(d, r), c), loc), pre, loc);
    if (!b) {
        re[0] = MUL(a, r);
        im[0] = neg(a);
        re[1] = a;
        im[1] = neg(MUL(a, r));
    } else {
        re[0] = ADD(MUL(a, r), b);
        im[0] = SUB(MUL(b, r), a);
        re[1] = ADD(MUL(b, r), a);
        im[1] = SUB(b, MUL(a, r));
    }
    for (k = 0; k < 2; k++) {
        re[k] = mk_binary(N_DIV, re[k], den, loc);
        im[k] = mk_binary(N_DIV, im[k], den, loc);
    }
    return cx_make(mk_cond(less, re[0], re[1], loc), mk_cond(less, im[0], im[1], loc), loc);
}

struct node *cx_binary(int op, struct node *x, struct node *y, loc_t loc)
{
    struct node *pre = NULL, *a, *b, *c, *d, *re, *im, *r;
    struct type *s = is_complex(x->type) ? x->type->base : x->type;
    struct type *t = is_complex(y->type) ? y->type->base : y->type;

    if (!is_arith(s) || !is_arith(t)
        || !(op == N_ADD || op == N_SUB || op == N_MUL || op == N_DIV || op == N_EQ || op == N_NE)) {
        error_at(loc, "invalid operands to an operator ('%s' and '%s')", type_str(x->type),
                 type_str(y->type));
        return error_node(loc);
    }
    t = usual_arith(s, t);
    parts(x, t, &pre, &a, &b, loc);
    parts(y, t, &pre, &c, &d, loc);
    switch (op) {
    case N_EQ: case N_NE:
        re = mk_binary(op, a, c, loc);
        im = mk_binary(op, b ? b : mk_num(t, 0, loc), d ? d : mk_num(t, 0, loc), loc);
        return then(pre, mk_binary(op == N_EQ ? N_AND : N_OR, re, im, loc), loc);
    case N_ADD: case N_SUB:             /* a real operand has no imaginary part, not +0 */
        re = mk_binary(op, a, c, loc);
        im = b && d ? mk_binary(op, b, d, loc) : b ? b : op == N_ADD ? d : neg(d);
        break;
    case N_MUL:
        if (b && d) {
            re = SUB(MUL(a, c), MUL(b, d));
            im = ADD(MUL(a, d), MUL(b, c));
        } else {
            re = MUL(a, c);
            im = b ? MUL(b, c) : MUL(a, d);
        }
        break;
    default:
        if (!d) {
            re = mk_binary(N_DIV, a, c, loc);
            im = mk_binary(N_DIV, b, c, loc);
        } else if (is_float(t)) {
            r = divide(a, b, c, d, &pre, loc);
            return then(pre, r, loc);
        } else {
            struct node *den = hold(ADD(MUL(c, c), MUL(d, d)), &pre, loc);
            re = b ? ADD(MUL(a, c), MUL(b, d)) : MUL(a, c);
            im = b ? SUB(MUL(b, c), MUL(a, d)) : neg(MUL(a, d));
            re = mk_binary(N_DIV, re, den, loc);
            im = mk_binary(N_DIV, im, den, loc);
        }
        break;
    }
    re = mk_cast(re, t);
    im = mk_cast(im, t);
    return then(pre, cx_make(re, im, loc), loc);
}

/* a op= b, a++, ++a when either side is complex. */
struct node *cx_compound(int nodeop, int op, struct node *a, struct node *b, loc_t loc)
{
    struct node *pre = NULL, *old = NULL, *r;

    if (a->op != N_VAR)
        a = mk_deref(hold(mk_addr(a, loc), &pre, loc), loc);
    if (nodeop == N_POSTOP)
        old = hold(a, &pre, loc);
    r = then(pre, mk_assign(a, mk_binary(op, a, b, loc), loc), loc);
    return old ? mk_comma(r, old, loc) : r;
}
