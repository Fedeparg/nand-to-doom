/* 64-bit operations that need control flow, before legalisation: branches on
 * comparisons look at the high words first, shifts by a variable distance are done in
 * place instead of in the runtime library. */
#include "opt.h"

static struct ir_func *fn;
static struct defs du;
static struct block *cb;                /* new code goes to the end of this block ... */
static struct ins *pos;                 /* ... or before this instruction */
static loc_t loc;

static struct ins *put(int op, int ty, int a, int b)
{
    struct ins *i = new_ins(irmem, op);

    i->ty = (uint8_t)ty;
    i->a = a;
    i->b = b;
    i->loc = loc;
    if (op >= IR_EQ && op <= IR_LEU)
        i->aty = IT_I32;
    if (ty != IT_VOID)
        i->dst = new_vreg(fn, ty);
    if (pos)
        ir_insert_before(cb, pos, i);
    else
        ir_append(cb, i);
    return i;
}

static int op2(int op, int a, int b)
{
    return put(op, IT_I32, a, b)->dst;
}

static int constant(int ty, uint64_t k)
{
    struct ins *i = put(IR_CONST, ty, -1, -1);

    i->imm = k;
    return i->dst;
}

static int low(int v)
{
    struct ins *d = v < du.cap ? du.def[v] : NULL;

    if (d && d->op == IR_CONST)
        return constant(IT_I32, d->imm & 0xffffffffu);
    return put(IR_TRUNC, IT_I32, v, -1)->dst;
}

static int high(int v)
{
    struct ins *d = v < du.cap ? du.def[v] : NULL;
    int k;

    if (d && d->op == IR_CONST)
        return constant(IT_I32, d->imm >> 32);
    k = constant(IT_I32, 32);
    return put(IR_TRUNC, IT_I32, put(IR_SHRU, IT_I64, v, k)->dst, -1)->dst;
}

static void branch(int cond, struct block *t, struct block *f)
{
    struct ins *i = put(IR_BR, IT_VOID, cond, -1);

    i->t = t;
    i->f = f;
}

/* s gets an edge from q that carries the same values as the one from b. */
static void same_edge(struct block *s, struct block *b, struct block *q)
{
    struct ins *p;

    for (p = s->first; p->op == IR_PHI; p = p->next)
        if (phi_index(p, q) < 0)
            phi_add(p, q, p->x.phi->args[phi_index(p, b)]);
}

static void split_branch(struct block *b)
{
    struct ins *t = b->last, *c = du.def[t->a];
    struct block *yes = t->t, *no = t->f, *second, *third;
    int x = c->a, y = c->b, op = c->op, xh, yh, xl, yl;

    loc = t->loc;
    if (op == IR_LES || op == IR_LEU) { /* x <= y  is  !(y < x) */
        struct block *s = yes;
        yes = no;
        no = s;
        x = c->b;
        y = c->a;
    }
    if (op == IR_EQ) {
        struct block *s = yes;
        yes = no;
        no = s;
    }
    cb = b;
    pos = t;
    xh = high(x);
    yh = high(y);
    xl = low(x);
    yl = low(y);
    ir_remove(b, t);
    pos = NULL;
    second = opt_block(fn, b, b->depth);
    if (op == IR_EQ || op == IR_NE) {   /* yes: they differ */
        branch(op2(IR_NE, xh, yh), yes, second);
        cb = second;
        branch(op2(IR_NE, xl, yl), yes, no);
        same_edge(yes, b, second);
        same_edge(no, b, second);
        return;
    }
    third = opt_block(fn, second, b->depth);
    branch(op2(op == IR_LTS || op == IR_LES ? IR_LTS : IR_LTU, xh, yh), yes, second);
    cb = second;
    branch(op2(IR_NE, xh, yh), no, third);
    cb = third;
    branch(op2(IR_LTU, xl, yl), yes, no);
    same_edge(yes, b, third);
    same_edge(no, b, second);
    same_edge(no, b, third);
}

static int join2(struct block *at, struct block *p, int a, struct block *q, int b)
{
    struct ins *i = new_ins(irmem, IR_PHI);

    i->ty = IT_I32;
    i->dst = new_vreg(fn, IT_I32);
    i->loc = loc;
    i->x.phi = NEW(irmem, struct ir_phi);
    phi_add(i, p, a);
    phi_add(i, q, b);
    ir_insert_before(at, at->first, i);
    return i->dst;
}

/* Shift i in block b; what follows it moves to a new block, which is returned.
 * 32-bit shifts take their distance modulo 32. */
static struct block *split_shift(struct block *b, struct ins *i)
{
    struct block *rest = opt_block(fn, b, b->depth), *far, *near;
    struct ins *n, *p;
    int op = i->op, d = i->b, xl, xh, l1, h1, l2, h2, t, k, v;

    loc = i->loc;
    while (i->next) {
        n = i->next;
        ir_remove(b, n);
        ir_append(rest, n);
    }
    for (k = ir_nsuccs(rest->last) - 1; k >= 0; k--)
        for (p = ir_succ(rest->last, k)->first; p->op == IR_PHI; p = p->next)
            for (v = 0; v < p->x.phi->n; v++)
                if (p->x.phi->preds[v] == b)
                    p->x.phi->preds[v] = rest;
    near = opt_block(fn, b, b->depth);
    far = opt_block(fn, near, b->depth);
    cb = b;
    pos = i;
    xl = low(i->a);
    xh = high(i->a);
    t = op2(IR_LTU, d, constant(IT_I32, 32));
    pos = NULL;
    ir_remove(b, i);
    branch(t, near, far);
    cb = near;                          /* the bits that cross over: shifted by 1, then 31 - d */
    t = put(IR_NOT, IT_I32, d, -1)->dst;
    if (op == IR_SHL) {
        t = op2(IR_SHRU, op2(IR_SHRU, xl, constant(IT_I32, 1)), t);
        h1 = op2(IR_OR, op2(IR_SHL, xh, d), t);
        l1 = op2(IR_SHL, xl, d);
    } else {
        t = op2(IR_SHL, op2(IR_SHL, xh, constant(IT_I32, 1)), t);
        l1 = op2(IR_OR, op2(IR_SHRU, xl, d), t);
        h1 = op2(op, xh, d);
    }
    put(IR_JMP, IT_VOID, -1, -1)->t = rest;
    cb = far;
    if (op == IR_SHL) {
        h2 = op2(IR_SHL, xl, d);
        l2 = constant(IT_I32, 0);
    } else {
        l2 = op2(op, xh, d);
        h2 = op == IR_SHRU ? constant(IT_I32, 0) : op2(IR_SHRS, xh, constant(IT_I32, 31));
    }
    put(IR_JMP, IT_VOID, -1, -1)->t = rest;
    cb = rest;
    pos = rest->first;
    h1 = join2(rest, near, h1, far, h2);
    l1 = join2(rest, near, l1, far, l2);
    h1 = put(IR_ZEXT, IT_I64, h1, -1)->dst;
    h1 = put(IR_SHL, IT_I64, h1, constant(IT_I32, 32))->dst;
    l1 = put(IR_ZEXT, IT_I64, l1, -1)->dst;
    put(IR_OR, IT_I64, h1, l1)->dst = i->dst;
    return rest;
}

void pass_expand64(struct ir_func *f)
{
    struct block *b, *next;
    struct ins *i, *d;

    fn = f;
    find_defs(f, &du);
    for (b = f->blocks; b; b = next) {
        next = b->next;
        for (i = b->first; i; i = i->next) {
            if (i->op == IR_BR && i->t != i->f && i->a < du.cap && (d = du.def[i->a]) != NULL && d->op >= IR_EQ
                && d->op <= IR_LEU && d->aty == IT_I64 && du.uses[i->a] == 1) {
                split_branch(b);
                break;
            }
            if ((i->op == IR_SHL || i->op == IR_SHRS || i->op == IR_SHRU) && i->ty == IT_I64 && i->b < du.cap
                && (d = du.def[i->b]) != NULL && d->op != IR_CONST) {
                next = split_shift(b, i);
                break;
            }
        }
    }
}
