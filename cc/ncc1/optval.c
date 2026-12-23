/* Values: constant folding, algebraic simplification, global value numbering and
 * elimination of redundant loads, all in one walk over the dominator tree; and dead
 * code elimination. */
#include <string.h>
#include "opt.h"

static struct ir_func *fn;
static struct defs du;
static int cap;                         /* length of the arrays by vreg */
static int *repl;                       /* the value to use instead of a vreg, or -1 */
static int *fact;                       /* constant + a vreg is known to be here, or -1 */

/* What is known about the range of a value: it fits in 'u' bits unsigned and in 's'
 * bits signed. u = 0 for not computed yet. */
struct bits {
    uint8_t u, s;
};
static struct bits *bits;
#define UNKNOWN 255

static struct block *cur;               /* block and instruction being processed */

static void grow(void)                  /* room for all vregs */
{
    int n = fn->nvregs * 2 + 64, k;
    struct ins **def = NEWN(&tmpmem, struct ins *, n);
    struct block **blk = NEWN(&tmpmem, struct block *, n);
    int *uses = NEWN(&tmpmem, int, n), *r = NEWN(&tmpmem, int, n), *f = NEWN(&tmpmem, int, n);
    struct bits *bt = NEWN(&tmpmem, struct bits, n);

    if (cap) {
        memcpy(def, du.def, (size_t)cap * sizeof *def);
        memcpy(blk, du.blk, (size_t)cap * sizeof *blk);
        memcpy(uses, du.uses, (size_t)cap * sizeof *uses);
        memcpy(r, repl, (size_t)cap * sizeof *r);
        memcpy(f, fact, (size_t)cap * sizeof *f);
        memcpy(bt, bits, (size_t)cap * sizeof *bt);
    }
    for (k = cap; k < n; k++) {
        r[k] = f[k] = -1;
        bt[k].u = bt[k].s = UNKNOWN;
    }
    du.def = def;
    du.blk = blk;
    du.uses = uses;
    repl = r;
    fact = f;
    bits = bt;
    cap = n;
}

static int new_value(int ty)
{
    int v = new_vreg(fn, ty);

    if (v >= cap)
        grow();
    return v;
}

static int leader(int v)
{
    while (repl[v] >= 0)
        v = repl[v];
    return v;
}

static int width(int ty)
{
    return ty == IT_I64 || ty == IT_F64 ? 64 : 32;
}

static int constant(int v, uint64_t *k)
{
    struct ins *d = du.def[v];

    if (!d || d->op != IR_CONST)
        return 0;
    *k = d->imm;
    return 1;
}

static int fits12(uint64_t k)
{
    return ((k + 2048) & 0xffffffffu) < 4096;
}

/* ---- value table ------------------------------------------------------ */

struct entry {
    struct entry *next;
    struct ins *i;
    uint32_t hash;
};

static struct entry **table, **leaves;  /* expressions by scope; constants and addresses */
static uint32_t table_size;
static struct entry **added;            /* for leaving scopes */
static int nadded, capadded;
static struct ins *leaf_end;            /* leaves are placed before this in the entry block */

static uint32_t mix(uint32_t h, uint32_t x)
{
    h ^= x;
    h *= 0x9e3779b1u;
    return h ^ h >> 15;
}

static uint32_t hash_ins(struct ins *i)
{
    uint32_t h = mix(i->op, (uint32_t)i->ty << 8 | i->aty);
    int k;

    h = mix(h, (uint32_t)i->a);
    h = mix(h, (uint32_t)i->b);
    h = mix(h, (uint32_t)(i->imm & 0xffffffffu));
    if (i->op == IR_CONST)
        h = mix(h, (uint32_t)(i->imm >> 32));
    if (i->op == IR_SYM)                /* never by address */
        h = mix(h, i->sym->name ? i->sym->name->hash : 7);
    if (i->op == IR_CALL)
        for (k = 0; k < i->x.call->nargs; k++)
            h = mix(h, (uint32_t)i->x.call->args[k]);
    if (i->op == IR_PHI)
        for (k = 0; k < i->x.phi->n; k++)
            h = mix(h, (uint32_t)i->x.phi->args[k]);
    return h;
}

static int same_value(struct ins *i, struct ins *j)
{
    int k;

    if (i->op != j->op || i->ty != j->ty || i->aty != j->aty || i->a != j->a || i->b != j->b
        || i->imm != j->imm || i->sym != j->sym || i->slot != j->slot)
        return 0;
    if (i->op == IR_CALL) {
        if (i->x.call->nargs != j->x.call->nargs)
            return 0;
        for (k = 0; k < i->x.call->nargs; k++)
            if (i->x.call->args[k] != j->x.call->args[k])
                return 0;
        return i->dst2 < 0 || j->dst2 >= 0;
    }
    if (i->op == IR_PHI) {
        if (i->x.phi->n != j->x.phi->n || du.blk[i->dst] != du.blk[j->dst])
            return 0;
        for (k = 0; k < i->x.phi->n; k++)
            if (i->x.phi->args[k] != j->x.phi->args[k])
                return 0;
    }
    return 1;
}

static struct ins *find_value(struct entry **t, struct ins *i, uint32_t h)
{
    struct entry *e;

    for (e = t[h & (table_size - 1)]; e; e = e->next)
        if (e->hash == h && same_value(i, e->i))
            return e->i;
    return NULL;
}

static void add_value(struct entry **t, struct ins *i, uint32_t h)
{
    struct entry *e = NEW(&tmpmem, struct entry);

    e->i = i;
    e->hash = h;
    e->next = t[h & (table_size - 1)];
    t[h & (table_size - 1)] = e;
    if (t == leaves)
        return;
    if (nadded == capadded) {
        capadded = capadded ? capadded * 2 : 256;
        added = xrealloc(added, (size_t)capadded * sizeof *added);
    }
    added[nadded++] = e;
}

static void leave_scope_values(int mark)
{
    while (nadded > mark) {
        struct entry *e = added[--nadded];
        table[e->hash & (table_size - 1)] = e->next;
    }
}

/* ---- ranges ----------------------------------------------------------- */

static int bit_length(uint64_t v)
{
    int n = 0;

    while (v) {
        v >>= 1;
        n++;
    }
    return n;
}

static int ubits(int v)
{
    int w = width(fn->vtypes[v]);

    return bits[v].u < w ? bits[v].u : w;
}

static int sbits(int v)
{
    int w = width(fn->vtypes[v]);

    return bits[v].s < w ? bits[v].s : w;
}

static int imin(int a, int b)
{
    return a < b ? a : b;
}

static int imax(int a, int b)
{
    return a > b ? a : b;
}

static void memory_bits(int mty, int *u, int *s)
{
    if (mty == MT_U8 || mty == MT_U16)
        *u = 8 * mt_size(mty);
    else if (mty == MT_S8 || mty == MT_S16)
        *s = 8 * mt_size(mty);
}

static void find_bits(struct ins *i)
{
    int w, u, s, au = 64, as = 64, bu = 64, bs = 64, k;
    uint64_t c = 0;
    int has_c;

    if (i->dst < 0 || (i->ty != IT_I32 && i->ty != IT_I64))
        return;
    w = width(i->ty);
    u = s = w;
    if (i->a >= 0) {
        au = ubits(i->a);
        as = sbits(i->a);
    }
    has_c = i->b >= 0 && constant(i->b, &c);
    if (i->b >= 0) {
        bu = ubits(i->b);
        bs = sbits(i->b);
    }
    switch (i->op) {
    case IR_CONST:
        u = bit_length(i->imm);
        c = i->imm >> (w - 1) & 1 ? ~i->imm & (w == 32 ? 0xffffffffu : ~(uint64_t)0) : i->imm;
        s = bit_length(c) + 1;
        break;
    case IR_LOAD: case IR_PARAM: memory_bits(i->mty, &u, &s); break;
    case IR_ZEXT8: u = imin(au, 8); break;
    case IR_ZEXT16: u = imin(au, 16); break;
    case IR_SEXT8: s = imin(as, 8); u = au < 8 ? au : w; break;
    case IR_SEXT16: s = imin(as, 16); u = au < 16 ? au : w; break;
    case IR_EQ: case IR_NE: case IR_LTS: case IR_LES: case IR_LTU: case IR_LEU:
    case IR_FEQ: case IR_FNE: case IR_FLT: case IR_FLE: case IR_FGT: case IR_FGE:
        u = 1;
        break;
    case IR_AND: u = imin(au, bu); s = imax(as, bs); break;
    case IR_OR: case IR_XOR: u = imax(au, bu); s = imax(as, bs); break;
    case IR_ADD: u = imax(au, bu) + 1; s = imax(as, bs) + 1; break;
    case IR_SUB: s = imax(as, bs) + 1; break;
    case IR_NEG: s = as + 1; break;
    case IR_NOT: s = as; break;
    case IR_MUL: u = au + bu; s = as + bs; break;
    case IR_SHL:
        if (has_c && c < (uint64_t)w) {
            u = au + (int)c;
            s = as + (int)c;
        }
        break;
    case IR_SHRU: case IR_SHRS:
        if (!has_c || c >= (uint64_t)w)
            break;
        if (i->op == IR_SHRU || au < w)
            u = imax(au - (int)c, 0);
        if (i->op == IR_SHRS)
            s = imax(as - (int)c, 1);
        break;
    case IR_DIVU: u = has_c && c ? au - bit_length(c) + 1 : w; u = imax(u, 0); break;
    case IR_REMU: u = has_c && c ? imin(au, bit_length(c - 1)) : w; break;
    case IR_REMS:
        if (has_c && c && au < w)
            u = imin(au, bs);
        if (has_c && c)
            s = imin(as, bs);
        break;
    case IR_SEXT: s = as; u = au < 32 ? au : w; break;
    case IR_ZEXT: u = au; break;
    case IR_TRUNC: u = imin(au, w); s = imin(as, w); break;
    case IR_COPY: u = au; s = as; break;
    case IR_PHI:
        if (i->mty != MT_NONE)
            memory_bits(i->mty, &u, &s);
        au = as = 0;
        for (k = 0; k < i->x.phi->n; k++) {
            au = imax(au, ubits(i->x.phi->args[k]));
            as = imax(as, sbits(i->x.phi->args[k]));
        }
        u = imin(u, au);
        s = imin(s, as);
        break;
    default:
        break;
    }
    u = imin(u, w);
    if (u < w)
        s = imin(s, u + 1);
    s = imin(s, w);
    bits[i->dst].u = (uint8_t)u;
    bits[i->dst].s = (uint8_t)s;
}

/* ---- building --------------------------------------------------------- */

static int visit(struct ins *i, struct ins *pos);

/* Constants and addresses live in the entry block, one of each: they cost nothing
 * there, instruction selection computes them where they are needed. */
static int leaf(int op, int ty, uint64_t imm, struct symbol *sym, int slot)
{
    struct ins t, *i;
    uint32_t h;

    memset(&t, 0, sizeof t);
    t.op = (uint8_t)op;
    t.ty = (uint8_t)ty;
    t.dst = t.dst2 = t.a = t.b = -1;
    t.slot = slot;
    t.sym = sym;
    t.imm = width(ty) == 32 ? imm & 0xffffffffu : imm;
    h = hash_ins(&t);
    i = find_value(leaves, &t, h);
    if (i)
        return i->dst;
    i = new_ins(irmem, op);
    *i = t;
    i->dst = new_value(ty);
    i->loc = fn->blocks->first->loc;
    ir_insert_before(fn->blocks, leaf_end, i);
    du.def[i->dst] = i;
    du.blk[i->dst] = fn->blocks;
    add_value(leaves, i, h);
    find_bits(i);
    return i->dst;
}

static int konst(int ty, uint64_t k)
{
    return leaf(IR_CONST, ty, k, NULL, -1);
}

/* A new instruction before pos, simplified and numbered like any other. */
static int build(struct ins *pos, int op, int ty, int a, int b)
{
    struct ins *i = new_ins(irmem, op);
    int v;

    i->ty = (uint8_t)ty;
    i->a = a;
    i->b = b;
    i->loc = pos->loc;
    if (op >= IR_EQ && op <= IR_LEU) {
        i->aty = (uint8_t)ty;
        i->ty = IT_I32;
    }
    i->dst = new_value(i->ty);
    du.uses[a]++;
    if (b >= 0)
        du.uses[b]++;
    ir_insert_before(cur, pos, i);
    v = visit(i, i);
    return v;
}

static int build_i(struct ins *pos, int op, int ty, int a, uint64_t k)
{
    return build(pos, op, ty, a, konst(op == IR_SHL || op == IR_SHRS || op == IR_SHRU ? IT_I32 : ty, k));
}

static void set_op(struct ins *i, int op, int a, int b)
{
    i->op = (uint8_t)op;
    i->a = a;
    i->b = b;
    du.uses[a]++;                       /* never too low */
    if (b >= 0)
        du.uses[b]++;
}

/* ---- simplification --------------------------------------------------- */

#define CHANGED (-2)                    /* i was rewritten: look again */
#define NOTHING (-1)

static struct ins *def_op(int v, int op)
{
    struct ins *d = du.def[v];

    return d && d->op == op ? d : NULL;
}

/* v = x op constant? */
static struct ins *def_const(int v, int op, uint64_t *k)
{
    struct ins *d = def_op(v, op);

    return d && constant(d->b, k) ? d : NULL;
}

static int is_address(int v)
{
    struct ins *d = du.def[v];

    return d && (d->op == IR_SYM || d->op == IR_SLOT);
}

static int rank(int v)                  /* operand order of commutative operations */
{
    struct ins *d = du.def[v];

    return d && d->op == IR_CONST ? 2 : is_address(v) ? 1 : 0;
}

static int log2_of(uint64_t k)
{
    return k && !(k & (k - 1)) ? bit_length(k) - 1 : -1;
}

static int inverse_compare(struct ins *pos, struct ins *c)
{
    switch (c->op) {
    case IR_EQ: return build(pos, IR_NE, c->aty, c->a, c->b);
    case IR_NE: return build(pos, IR_EQ, c->aty, c->a, c->b);
    case IR_LTS: return build(pos, IR_LES, c->aty, c->b, c->a);
    case IR_LES: return build(pos, IR_LTS, c->aty, c->b, c->a);
    case IR_LTU: return build(pos, IR_LEU, c->aty, c->b, c->a);
    default: return build(pos, IR_LTU, c->aty, c->b, c->a);
    }
}

static int is_compare(const struct ins *d)
{
    return d && d->op >= IR_EQ && d->op <= IR_LEU;
}

static int simplify_add(struct ins *i, struct ins *pos)
{
    int ty = i->ty, a = i->a, b = i->b, t;
    uint64_t k, k2;
    struct ins *d;

    if (constant(b, &k)) {
        if (k == 0)
            return a;
        if ((d = def_const(a, IR_ADD, &k2)) != NULL) {
            set_op(i, IR_ADD, d->a, konst(ty, k + k2));
            return CHANGED;
        }
        if (is_address(a)) {
            d = du.def[a];
            return leaf(d->op, IT_I32, d->imm + k, d->sym, d->slot);
        }
        return NOTHING;
    }
    if ((d = def_op(b, IR_NEG)) != NULL) {
        set_op(i, IR_SUB, a, d->a);
        return CHANGED;
    }
    if ((d = def_op(a, IR_NEG)) != NULL) {
        set_op(i, IR_SUB, b, d->a);
        return CHANGED;
    }
    if ((d = def_op(a, IR_SUB)) != NULL && d->b == b)
        return d->a;
    if ((d = def_op(b, IR_SUB)) != NULL && d->b == a)
        return d->a;
    if (a == b) {
        set_op(i, IR_SHL, a, konst(IT_I32, 1));
        return CHANGED;
    }
    if (ty != IT_I32)
        return NOTHING;
    /* move constants outwards, where they become offsets or meet others */
    if ((d = def_const(a, IR_ADD, &k)) != NULL && (du.uses[a] == 1 || is_address(b))) {
        if (is_address(b)) {
            struct ins *s = du.def[b];
            set_op(i, IR_ADD, d->a, leaf(s->op, IT_I32, s->imm + k, s->sym, s->slot));
            return CHANGED;
        }
        t = build(pos, IR_ADD, ty, d->a, b);
        set_op(i, IR_ADD, t, konst(ty, k));
        return CHANGED;
    }
    if ((d = def_const(b, IR_ADD, &k)) != NULL && du.uses[b] == 1) {
        t = build(pos, IR_ADD, ty, a, d->a);
        set_op(i, IR_ADD, t, konst(ty, k));
        return CHANGED;
    }
    return NOTHING;
}

static int simplify_sub(struct ins *i, struct ins *pos)
{
    int ty = i->ty, a = i->a, b = i->b, t;
    uint64_t k;
    struct ins *d;

    if (a == b)
        return konst(ty, 0);
    if (constant(b, &k)) {
        set_op(i, IR_ADD, a, konst(ty, 0 - k));
        return CHANGED;
    }
    if (constant(a, &k) && k == 0) {
        set_op(i, IR_NEG, b, -1);
        return CHANGED;
    }
    if ((d = def_op(b, IR_NEG)) != NULL) {
        set_op(i, IR_ADD, a, d->a);
        return CHANGED;
    }
    if ((d = def_op(a, IR_ADD)) != NULL && (d->a == b || d->b == b))
        return d->a == b ? d->b : d->a;
    if ((d = def_op(b, IR_ADD)) != NULL && (d->a == a || d->b == a)) {
        set_op(i, IR_NEG, d->a == a ? d->b : d->a, -1);
        return CHANGED;
    }
    if (ty != IT_I32)
        return NOTHING;
    if ((d = def_const(a, IR_ADD, &k)) != NULL && du.uses[a] == 1) {
        t = build(pos, IR_SUB, ty, d->a, b);
        set_op(i, IR_ADD, t, konst(ty, k));
        return CHANGED;
    }
    if ((d = def_const(b, IR_ADD, &k)) != NULL && du.uses[b] == 1) {
        t = build(pos, IR_SUB, ty, a, d->a);
        set_op(i, IR_ADD, t, konst(ty, 0 - k));
        return CHANGED;
    }
    return NOTHING;
}

static int simplify_mul(struct ins *i, struct ins *pos)
{
    int ty = i->ty, n, t;
    uint64_t k, k2;
    struct ins *d;

    if (!constant(i->b, &k))
        return NOTHING;
    if (k == 0)
        return i->b;
    if (k == 1)
        return i->a;
    if ((n = log2_of(k)) > 0) {
        set_op(i, IR_SHL, i->a, konst(IT_I32, (uint64_t)n));
        return CHANGED;
    }
    if (k == (ty == IT_I32 ? 0xffffffffu : ~(uint64_t)0)) {
        set_op(i, IR_NEG, i->a, -1);
        return CHANGED;
    }
    if ((d = def_const(i->a, IR_MUL, &k2)) != NULL) {
        set_op(i, IR_MUL, d->a, konst(ty, k * k2));
        return CHANGED;
    }
    if ((d = def_const(i->a, IR_SHL, &k2)) != NULL && k2 < (uint64_t)width(ty)) {
        set_op(i, IR_MUL, d->a, konst(ty, k << k2));
        return CHANGED;
    }
    if (ty == IT_I32 && (d = def_const(i->a, IR_ADD, &k2)) != NULL) {
        t = build_i(pos, IR_MUL, ty, d->a, k);
        set_op(i, IR_ADD, t, konst(ty, k * k2));
        return CHANGED;
    }
    return NOTHING;
}

/* Every instruction takes the same time on our machine, division included, so 32-bit
 * division is only replaced by a single instruction. */
static int simplify_div(struct ins *i, struct ins *pos)
{
    int ty = i->ty, w = width(ty), n, t, s, rem = i->op == IR_REMS || i->op == IR_REMU;
    int sgn = i->op == IR_DIVS || i->op == IR_REMS;
    uint64_t k;

    if (constant(i->b, &k)) {
        if (k == 1)
            return rem ? konst(ty, 0) : i->a;
        n = log2_of(k);
        if (sgn && ubits(i->a) < w && k >> (w - 1) == 0) {
            i->op = rem ? IR_REMU : IR_DIVU;
            return CHANGED;
        }
        if (n > 0 && !sgn) {
            if (rem)
                set_op(i, IR_AND, i->a, konst(ty, k - 1));
            else
                set_op(i, IR_SHRU, i->a, konst(IT_I32, (uint64_t)n));
            return CHANGED;
        }
        if (n > 0 && ty == IT_I64 && n < 63) {  /* round towards zero, then shift */
            s = build_i(pos, IR_SHRS, ty, i->a, 63);
            s = build_i(pos, IR_SHRU, ty, s, (uint64_t)(64 - n));
            t = build(pos, IR_ADD, ty, i->a, s);
            if (rem) {
                t = build_i(pos, IR_AND, ty, t, 0 - k);
                set_op(i, IR_SUB, i->a, t);
            } else {
                set_op(i, IR_SHRS, t, konst(IT_I32, (uint64_t)n));
            }
            return CHANGED;
        }
    }
    if (ty == IT_I64) {                 /* narrow operands: the hardware can do it */
        int uns = ubits(i->a) <= 32 && ubits(i->b) <= 32;
        if (uns && constant(i->b, &k) ? k != 0 : 0) {
            t = build(pos, IR_TRUNC, IT_I32, i->a, -1);
            s = build(pos, IR_TRUNC, IT_I32, i->b, -1);
            t = build(pos, rem ? IR_REMU : IR_DIVU, IT_I32, t, s);
            set_op(i, IR_ZEXT, t, -1);
            return CHANGED;
        }
        if (sgn && sbits(i->a) < 32 && sbits(i->b) <= 32 && constant(i->b, &k) && k != 0) {
            t = build(pos, IR_TRUNC, IT_I32, i->a, -1);
            s = build(pos, IR_TRUNC, IT_I32, i->b, -1);
            t = build(pos, rem ? IR_REMS : IR_DIVS, IT_I32, t, s);
            set_op(i, IR_SEXT, t, -1);
            return CHANGED;
        }
    }
    return NOTHING;
}

static uint64_t low_mask(int n)
{
    return n >= 64 ? ~(uint64_t)0 : ((uint64_t)1 << n) - 1;
}

static int simplify_logic(struct ins *i, struct ins *pos)
{
    int ty = i->ty, a = i->a, b = i->b;
    uint64_t k, k2, ones = low_mask(width(ty));
    struct ins *d, *e;

    if (a == b)
        return i->op == IR_XOR ? konst(ty, 0) : a;
    if (!constant(b, &k))
        return NOTHING;
    if (k == 0)
        return i->op == IR_AND ? b : a;
    if (k == ones) {
        if (i->op == IR_AND)
            return a;
        if (i->op == IR_OR)
            return b;
        set_op(i, IR_NOT, a, -1);
        return CHANGED;
    }
    if ((d = def_const(a, i->op, &k2)) != NULL) {
        uint64_t c = i->op == IR_AND ? k & k2 : i->op == IR_OR ? k | k2 : k ^ k2;
        set_op(i, i->op, d->a, konst(ty, c));
        return CHANGED;
    }
    if (i->op == IR_XOR && k == 1 && is_compare(du.def[a]))
        return inverse_compare(pos, du.def[a]);
    if (i->op != IR_AND)
        return NOTHING;
    if ((low_mask(ubits(a)) & ~k) == 0)
        return a;
    if (ty == IT_I32 && k == 0xffff) {
        set_op(i, IR_ZEXT16, a, -1);
        return CHANGED;
    }
    if (ty == IT_I32 && (((d = def_op(a, IR_ZEXT16)) != NULL && k <= 0xffff)
                         || ((d = def_op(a, IR_SEXT16)) != NULL && k <= 0xffff)
                         || ((d = def_op(a, IR_SEXT8)) != NULL && k <= 0xff))) {
        set_op(i, IR_AND, d->a, b);
        return CHANGED;
    }
    /* bits set or taken from a constant below the mask do not matter */
    if ((d = def_const(a, IR_OR, &k2)) != NULL && (k & k2) == 0) {
        set_op(i, IR_AND, d->a, b);
        return CHANGED;
    }
    if ((d = def_op(a, IR_OR)) != NULL && du.uses[a] == 1
        && ((e = def_const(d->a, IR_AND, &k2)) != NULL || (e = def_const(d->b, IR_AND, &k2)) != NULL)
        && (k & k2) == 0) {
        set_op(i, IR_AND, e->dst == d->a ? d->b : d->a, b);
        return CHANGED;
    }
    return NOTHING;
}

static int simplify_shift(struct ins *i, struct ins *pos)
{
    int ty = i->ty, w = width(ty), op = i->op, t;
    uint64_t k, k2, k3;
    struct ins *d, *e;

    if (constant(i->a, &k) && k == 0)
        return i->a;
    if (!constant(i->b, &k) || k >= (uint64_t)w)
        return NOTHING;
    if (k == 0)
        return i->a;
    if (op == IR_SHRS && ubits(i->a) < w) {
        i->op = IR_SHRU;
        return CHANGED;
    }
    if ((d = def_const(i->a, op, &k2)) != NULL && k2 < (uint64_t)w) {
        if (k + k2 >= (uint64_t)w) {
            if (op != IR_SHRS)
                return konst(ty, 0);
            k = (uint64_t)w - 1 - k2;
        }
        set_op(i, op, d->a, konst(IT_I32, k + k2));
        return CHANGED;
    }
    if (op == IR_SHL) {
        if (ty != IT_I32)
            return NOTHING;
        if ((d = def_const(i->a, IR_ADD, &k2)) != NULL) {
            t = build_i(pos, IR_SHL, ty, d->a, k);
            set_op(i, IR_ADD, t, konst(ty, k2 << k));
            return CHANGED;
        }
        if (((d = def_const(i->a, IR_SHRU, &k2)) != NULL || (d = def_const(i->a, IR_SHRS, &k2)) != NULL)
            && k == k2 && k <= 11) {
            set_op(i, IR_AND, d->a, konst(ty, 0 - ((uint64_t)1 << k)));
            return CHANGED;
        }
        /* table[x >> n & m]: shift once */
        if ((d = def_const(i->a, IR_AND, &k2)) != NULL && du.uses[i->a] == 1 && k2 << k <= 2047
            && ((e = def_const(d->a, IR_SHRU, &k3)) != NULL || (e = def_const(d->a, IR_SHRS, &k3)) != NULL)
            && k3 >= k && k3 < 32) {
            t = build_i(pos, e->op, ty, e->a, k3 - k);
            set_op(i, IR_AND, t, konst(ty, k2 << k));
            return CHANGED;
        }
        return NOTHING;
    }
    if ((d = def_const(i->a, IR_SHL, &k2)) != NULL && k2 < (uint64_t)w) {
        int lossless = op == IR_SHRU ? ubits(d->a) + (int)k2 <= w : sbits(d->a) + (int)k2 <= w;
        if (lossless && k >= k2) {
            set_op(i, op, d->a, konst(IT_I32, k - k2));
            return CHANGED;
        }
        if (lossless) {
            set_op(i, IR_SHL, d->a, konst(IT_I32, k2 - k));
            return CHANGED;
        }
        if (k == k2 && ty == IT_I32) {
            if (op == IR_SHRU && k >= 21) {
                set_op(i, IR_AND, d->a, konst(ty, low_mask(32 - (int)k)));
                return CHANGED;
            }
            if (k == 16 || k == 24) {
                set_op(i, op == IR_SHRU ? IR_ZEXT16 : k == 16 ? IR_SEXT16 : IR_SEXT8, d->a, -1);
                return CHANGED;
            }
        }
    }
    if (op == IR_SHRU && ty == IT_I32 && (d = def_const(i->a, IR_AND, &k2)) != NULL
        && du.uses[i->a] == 1 && !fits12(k2) && fits12(k2 >> k)) {
        t = build_i(pos, IR_SHRU, ty, d->a, k);
        set_op(i, IR_AND, t, konst(ty, k2 >> k));
        return CHANGED;
    }
    return NOTHING;
}

/* Does narrowing to n low bits make the operation that computed v unnecessary? If so
 * return its operand. */
static int below(int v, int n)
{
    struct ins *d = du.def[v];
    uint64_t k;

    if (!d)
        return v;
    switch (d->op) {
    case IR_ZEXT8: case IR_SEXT8:
        return n <= 8 ? d->a : v;
    case IR_ZEXT16: case IR_SEXT16:
        return n <= 16 ? d->a : v;
    case IR_AND:
        return constant(d->b, &k) && (~k & low_mask(n)) == 0 ? d->a : v;
    default:
        return v;
    }
}

static int simplify_ext(struct ins *i)
{
    int a = i->a, n = i->op == IR_ZEXT8 || i->op == IR_SEXT8 ? 8 : 16, v;

    if (i->op == IR_ZEXT8) {
        set_op(i, IR_AND, a, konst(IT_I32, 255));
        return CHANGED;
    }
    if (i->op == IR_ZEXT16 ? ubits(a) <= n : sbits(a) <= n)
        return a;
    v = below(a, n);
    if (v != a) {
        set_op(i, i->op, v, -1);
        return CHANGED;
    }
    return NOTHING;
}

static int simplify_equality(struct ins *i, struct ins *pos)
{
    int a = i->a, b = i->b, eq = i->op == IR_EQ, ty = i->aty, n;
    uint64_t k, k2;
    struct ins *d, *e;

    if (a == b)
        return konst(IT_I32, (uint64_t)eq);
    if (ty == IT_I64 && ubits(a) <= 32 && ubits(b) <= 32) {
        a = build(pos, IR_TRUNC, IT_I32, a, -1);
        b = build(pos, IR_TRUNC, IT_I32, b, -1);
        set_op(i, i->op, a, b);
        i->aty = IT_I32;
        return CHANGED;
    }
    if (ty == IT_I64 && sbits(a) <= 32 && sbits(b) <= 32) {
        a = build(pos, IR_TRUNC, IT_I32, a, -1);
        b = build(pos, IR_TRUNC, IT_I32, b, -1);
        set_op(i, i->op, a, b);
        i->aty = IT_I32;
        return CHANGED;
    }
    if (!constant(b, &k))
        return NOTHING;
    if (k & ~low_mask(ubits(a)))
        return konst(IT_I32, (uint64_t)!eq);
    if (ubits(a) == 1 && ty == IT_I32) {
        if (eq == (k == 1))
            return a;                   /* x == 1, x != 0 */
        if (is_compare(du.def[a]))
            return inverse_compare(pos, du.def[a]);
        if (k == 1) {                   /* compare with 0: no constant needed */
            set_op(i, eq ? IR_NE : IR_EQ, a, konst(ty, 0));
            return CHANGED;
        }
    }
    if ((d = def_const(a, IR_ADD, &k2)) != NULL) {
        set_op(i, i->op, d->a, konst(ty, k - k2));
        return CHANGED;
    }
    if ((d = def_const(a, IR_XOR, &k2)) != NULL) {
        set_op(i, i->op, d->a, konst(ty, k ^ k2));
        return CHANGED;
    }
    if (k == 0 && ((d = def_op(a, IR_SUB)) != NULL || (d = def_op(a, IR_XOR)) != NULL)) {
        set_op(i, i->op, d->a, d->b);
        return CHANGED;
    }
    if (k == 0 && (d = def_op(a, IR_NEG)) != NULL) {
        set_op(i, i->op, d->a, b);
        return CHANGED;
    }
    if (k == 0 && ty == IT_I32 && ((d = def_op(a, IR_SEXT16)) != NULL || (d = def_op(a, IR_ZEXT16)) != NULL
                                   || (d = def_op(a, IR_SEXT8)) != NULL)) {
        a = build_i(pos, IR_SHL, ty, d->a, d->op == IR_SEXT8 ? 24 : 16);
        set_op(i, i->op, a, b);
        return CHANGED;
    }
    if (k && (d = def_const(a, IR_AND, &k2)) != NULL && k == k2 && log2_of(k) >= 0) {
        set_op(i, eq ? IR_NE : IR_EQ, a, konst(ty, 0));
        return CHANGED;
    }
    /* x >> n == k on a masked or whole value: compare in place */
    if (k == 0 && ty == IT_I32 && (d = def_const(a, IR_AND, &k2)) != NULL && du.uses[a] == 1
        && (e = def_const(d->a, IR_SHRU, &k)) != NULL && k < 32 && (n = bit_length(k2)) + (int)k <= 11) {
        a = build_i(pos, IR_AND, ty, e->a, k2 << k);
        set_op(i, i->op, a, b);
        return CHANGED;
    }
    return NOTHING;
}

static int simplify_order(struct ins *i, struct ins *pos)
{
    int a = i->a, b = i->b, ty = i->aty, w = width(ty), op = i->op;
    int uns = op == IR_LTU || op == IR_LEU, strict = op == IR_LTS || op == IR_LTU;
    uint64_t k, top = (uint64_t)1 << (w - 1), max = low_mask(w);

    if (a == b)
        return konst(IT_I32, (uint64_t)!strict);
    if (!uns && ubits(a) < w && ubits(b) < w) { /* both not negative */
        i->op = strict ? IR_LTU : IR_LEU;
        return CHANGED;
    }
    if (ty == IT_I64 && (uns ? ubits(a) <= 32 && ubits(b) <= 32 : sbits(a) <= 32 && sbits(b) <= 32)) {
        a = build(pos, IR_TRUNC, IT_I32, a, -1);
        b = build(pos, IR_TRUNC, IT_I32, b, -1);
        set_op(i, op, a, b);
        i->aty = IT_I32;
        return CHANGED;
    }
    if (constant(b, &k)) {
        if (uns) {
            if (strict ? k == 0 : k == max)
                return konst(IT_I32, (uint64_t)!strict);
            if (ubits(a) < w && (strict ? k >> ubits(a) : (k + 1) >> ubits(a)))
                return konst(IT_I32, 1);        /* always below */
            if (strict ? k == 1 : k == 0) {
                set_op(i, IR_EQ, a, konst(ty, 0));
                return CHANGED;
            }
            if (!strict) {
                set_op(i, IR_LTU, a, konst(ty, k + 1));
                return CHANGED;
            }
            return NOTHING;
        }
        if (strict ? k == top : k == top - 1)
            return konst(IT_I32, (uint64_t)!strict);
        if (ubits(a) < w && (k & top || (strict && k == 0)))
            return konst(IT_I32, 0);
        if (strict && k == 1) {         /* 0 is free */
            set_op(i, IR_LES, a, konst(ty, 0));
            return CHANGED;
        }
        if (!strict && k != 0) {
            set_op(i, IR_LTS, a, konst(ty, k + 1));
            return CHANGED;
        }
        return NOTHING;
    }
    if (constant(a, &k)) {
        if (uns) {
            if (strict ? k == max : k == 0)
                return konst(IT_I32, (uint64_t)!strict);
            if (ubits(b) < w && (strict ? k >= low_mask(ubits(b)) : k > low_mask(ubits(b))))
                return konst(IT_I32, 0);
            if (strict ? k == 0 : k == 1) {
                set_op(i, IR_NE, b, konst(ty, 0));
                return CHANGED;
            }
            return NOTHING;
        }
        if (strict ? k == top - 1 : k == top)
            return konst(IT_I32, (uint64_t)!strict);
        if (ubits(b) < w && (k & top || (!strict && k == 0)))
            return konst(IT_I32, 1);
        if (strict && k == max) {
            set_op(i, IR_LES, konst(ty, 0), b);
            return CHANGED;
        }
        if (!strict && k == 1) {
            set_op(i, IR_LTS, konst(ty, 0), b);
            return CHANGED;
        }
    }
    return NOTHING;
}

static int simplify_phi(struct ins *i)
{
    struct ir_phi *p = i->x.phi;
    int k, v = -1;

    for (k = 0; k < p->n; k++) {
        int a = p->args[k];
        if (a == i->dst || a == v)
            continue;
        if (v >= 0)
            return NOTHING;
        v = a;
    }
    return v;
}

static int simplify(struct ins *i, struct ins *pos)
{
    uint64_t x = 0, y = 0, r;
    struct ins *d;

    if (i->a >= 0 && i->op < IR_LOAD && constant(i->a, &x) && (i->b < 0 || constant(i->b, &y))
        && fold_ins(i, x, y, &r))
        return konst(i->ty, r);
    switch (i->op) {
    case IR_ADD: case IR_MUL: case IR_AND: case IR_OR: case IR_XOR: case IR_EQ: case IR_NE:
    case IR_MULHU: case IR_MULHS: case IR_FADD: case IR_FMUL:
        if (rank(i->a) > rank(i->b) || (rank(i->a) == rank(i->b) && i->a > i->b)) {
            int t = i->a;
            i->a = i->b;
            i->b = t;
        }
        break;
    default:
        break;
    }
    switch (i->op) {
    case IR_COPY: return i->a;
    case IR_ADD: return simplify_add(i, pos);
    case IR_SUB: return simplify_sub(i, pos);
    case IR_MUL: return simplify_mul(i, pos);
    case IR_DIVS: case IR_DIVU: case IR_REMS: case IR_REMU: return simplify_div(i, pos);
    case IR_MULHU: case IR_MULHS:
        return constant(i->b, &y) && (y == 0 || (y == 1 && i->op == IR_MULHU)) ? konst(IT_I32, 0) : NOTHING;
    case IR_AND: case IR_OR: case IR_XOR: return simplify_logic(i, pos);
    case IR_SHL: case IR_SHRS: case IR_SHRU: return simplify_shift(i, pos);
    case IR_NEG:
        if ((d = def_op(i->a, IR_NEG)) != NULL)
            return d->a;
        if ((d = def_op(i->a, IR_SUB)) != NULL) {
            set_op(i, IR_SUB, d->b, d->a);
            return CHANGED;
        }
        return NOTHING;
    case IR_NOT: case IR_FNEG:
        return (d = def_op(i->a, i->op)) != NULL ? d->a : NOTHING;
    case IR_ZEXT8: case IR_SEXT8: case IR_ZEXT16: case IR_SEXT16: return simplify_ext(i);
    case IR_EQ: case IR_NE: return simplify_equality(i, pos);
    case IR_LTS: case IR_LES: case IR_LTU: case IR_LEU: return simplify_order(i, pos);
    case IR_SEXT:
        if (ubits(i->a) < 32) {
            i->op = IR_ZEXT;
            return CHANGED;
        }
        return NOTHING;
    case IR_TRUNC:
        if ((d = def_op(i->a, IR_ZEXT)) != NULL || (d = def_op(i->a, IR_SEXT)) != NULL)
            return d->a;
        return NOTHING;
    case IR_BITCAST:
        if (fn->vtypes[i->a] == i->ty)
            return i->a;
        if ((d = def_op(i->a, IR_BITCAST)) != NULL) {
            set_op(i, IR_BITCAST, d->a, -1);
            return CHANGED;
        }
        return NOTHING;
    case IR_PHI: return simplify_phi(i);
    default: return NOTHING;
    }
}

/* ---- memory ----------------------------------------------------------- */

struct avail {                          /* a memory location with a known value */
    struct ref r;
    int val;
    uint8_t mty;
    uint8_t raw;                        /* stored value: may need extending */
};
#define MAXAVAIL 32

struct snapshot {
    int n;
    struct avail *a;
};
static struct snapshot *at_exit;        /* by rpo number */
static struct avail avail[MAXAVAIL];
static int navail;

static void kill_store(const struct ref *r)
{
    int k, n = 0;

    for (k = 0; k < navail; k++)
        if (!may_alias(&avail[k].r, r))
            avail[n++] = avail[k];
    navail = n;
}

static void kill_call(void)
{
    int k, n = 0;

    for (k = 0; k < navail; k++)
        if (!call_may_write(&avail[k].r))
            avail[n++] = avail[k];
    navail = n;
}

static void remember(const struct ref *r, int mty, int val, int raw)
{
    if (navail == MAXAVAIL) {
        memmove(avail, avail + 1, (MAXAVAIL - 1) * sizeof *avail);
        navail--;
    }
    avail[navail].r = *r;
    avail[navail].val = val;
    avail[navail].mty = (uint8_t)mty;
    avail[navail++].raw = (uint8_t)raw;
}

static struct avail *recall(const struct ref *r)
{
    int k;

    for (k = navail - 1; k >= 0; k--)
        if (same_place(&avail[k].r, r))
            return &avail[k];
    return NULL;
}

/* Effect of i on the table of known values. */
static void memory_effect(struct ins *i)
{
    struct ref r;

    switch (i->op) {
    case IR_STORE:
        r = mem_ref(i->a, (uint32_t)(i->imm & 0xffffffffu), (uint32_t)mt_size(i->mty));
        kill_store(&r);
        break;
    case IR_MEMCPY: case IR_MEMZERO:
        r = mem_ref(i->a, 0, (uint32_t)i->imm);
        kill_store(&r);
        break;
    case IR_CALL:
        if (!(i->flags & INS_PURE))
            kill_call();
        break;
    case IR_ALLOCA: case IR_STACKRESTORE:
        navail = 0;
        break;
    default:
        break;
    }
}

static int extension(int mty)
{
    static const uint8_t op[] = {IR_COPY, IR_SEXT8, IR_ZEXT8, IR_SEXT16, IR_ZEXT16, IR_COPY, IR_COPY,
                                 IR_COPY, IR_COPY};
    return op[mty];
}

/* Fold constant parts of the address into the offset. */
static void fold_address(struct ins *i)
{
    for (;;) {
        struct ins *d = du.def[i->a];
        uint64_t k;
        if (!d)
            return;
        if ((d->op == IR_SYM || d->op == IR_SLOT) && d->imm) {
            i->imm = (i->imm + d->imm) & 0xffffffffu;
            i->a = leaf(d->op, IT_I32, 0, d->sym, d->slot);
            /* the position in the object can disprove the alignment of the type, when
             * members of packed structures are accessed through pointer arithmetic */
            while (i->align > 0 && (i->imm & (((uint64_t)1 << i->align) - 1)))
                i->align--;
        } else if (d->op == IR_ADD && constant(d->b, &k) && fits12(i->imm + k)) {
            i->imm = (i->imm + k) & 0xffffffffu;
            i->a = d->a;
            du.uses[i->a]++;
        } else {
            return;
        }
    }
}

static int do_load(struct ins *i)
{
    struct ref r;
    struct avail *a;

    fold_address(i);
    if (i->flags & INS_VOLATILE)
        return NOTHING;
    r = mem_ref(i->a, (uint32_t)(i->imm & 0xffffffffu), (uint32_t)mt_size(i->mty));
    a = recall(&r);
    if (a && (a->mty == i->mty || mt_itype(a->mty) == i->ty) && fn->vtypes[a->val] == i->ty) {
        if (a->mty == i->mty && !a->raw)
            return a->val;
        i->op = (uint8_t)extension(i->mty);
        i->a = a->val;
    } else if (a && mt_size(a->mty) >= 4) {     /* the same bits read as another type */
        i->op = IR_BITCAST;
        i->a = a->val;
    } else {
        remember(&r, i->mty, i->dst, 0);
        return NOTHING;
    }
    i->mty = MT_NONE;
    i->imm = 0;
    i->align = 0;
    du.uses[i->a]++;
    return CHANGED;
}

/* Returns 1 if the store can be removed. */
static int do_store(struct ins *i)
{
    struct ref r;
    struct avail *a;
    int raw = 0;

    fold_address(i);
    if (i->mty >= MT_S8 && i->mty <= MT_U16) {
        for (;;) {
            int v = below(i->b, 8 * mt_size(i->mty));
            if (v == i->b)
                break;
            i->b = v;
            du.uses[v]++;
        }
        raw = i->mty == MT_U8 ? ubits(i->b) > 8 : i->mty == MT_U16 ? ubits(i->b) > 16
            : sbits(i->b) > 8 * mt_size(i->mty);
    }
    r = mem_ref(i->a, (uint32_t)(i->imm & 0xffffffffu), (uint32_t)mt_size(i->mty));
    if (!(i->flags & INS_VOLATILE)) {
        a = recall(&r);
        if (a && a->val == i->b && mt_size(a->mty) == mt_size(i->mty))
            return 1;                   /* it is there already */
    }
    kill_store(&r);
    if (!(i->flags & INS_VOLATILE))
        remember(&r, i->mty, i->b, raw);
    return 0;
}

static void enter_memory(struct block *b)
{
    int k, j, n = 0;
    struct loop *l;

    navail = 0;
    if (b->npreds == 0)
        return;
    for (k = 0; k < b->npreds; k++) {
        struct block *p = b->preds[k];
        if (p->rpo >= b->rpo)
            continue;                   /* a loop: see below */
        if (n++ == 0) {
            navail = at_exit[p->rpo].n;
            if (navail)
                memcpy(avail, at_exit[p->rpo].a, (size_t)navail * sizeof *avail);
        } else {
            struct snapshot *s = &at_exit[p->rpo];
            int m = 0;
            for (j = 0; j < navail; j++) {
                int q;
                for (q = 0; q < s->n; q++)
                    if (s->a[q].val == avail[j].val && s->a[q].mty == avail[j].mty
                        && s->a[q].raw == avail[j].raw && same_place(&s->a[q].r, &avail[j].r))
                        break;
                if (q < s->n)
                    avail[m++] = avail[j];
            }
            navail = m;
        }
    }
    if (n == b->npreds || navail == 0)
        return;
    l = b->loop;
    if (cfg.irreducible || !l || l->header != b || l->nblocks > 200) {
        navail = 0;
        return;
    }
    for (k = b->rpo, n = 0; k < cfg.n && n < l->nblocks && navail; k++) {
        struct ins *i;
        if (!in_loop(cfg.rpo[k], l))
            continue;
        n++;
        for (i = cfg.rpo[k]->first; i && navail; i = i->next)
            memory_effect(i);
    }
}

static void leave_memory(struct block *b)
{
    struct snapshot *s = &at_exit[b->rpo];

    s->n = navail;
    if (navail) {
        s->a = NEWN(&tmpmem, struct avail, navail);
        memcpy(s->a, avail, (size_t)navail * sizeof *avail);
    }
}

/* ---- the walk --------------------------------------------------------- */

static int numbered(struct ins *i)      /* equal operands give equal results */
{
    if (i->op == IR_CALL)
        return (i->flags & INS_PURE) != 0;
    return i->dst >= 0 && (i->op < IR_LOAD || i->op == IR_VASTART || i->op == IR_FRAMEADDR
                           || i->op == IR_PHI);
}

/* Process instruction i, whose operands are final. Returns the vreg with its value:
 * i->dst, or another one after removing i. */
static int visit(struct ins *i, struct ins *pos)
{
    int v = NOTHING, rounds = 0;
    struct ins *same;
    uint32_t h;

    if (i->op == IR_CONST || i->op == IR_SYM || i->op == IR_SLOT) {
        h = hash_ins(i);
        same = find_value(leaves, i, h);
        if (!same && cur == fn->blocks) {
            add_value(leaves, i, h);
            du.def[i->dst] = i;
            du.blk[i->dst] = cur;
            find_bits(i);
            return i->dst;
        }
        v = same ? same->dst : leaf(i->op, i->ty, i->imm, i->sym, i->slot);
        if (v != i->dst) {
            repl[i->dst] = v;
            ir_remove(cur, i);
        }
        return v;
    }
    do {
        if (i->op == IR_LOAD)
            v = do_load(i);
        else if (i->dst >= 0)
            v = simplify(i, pos);
    } while (v == CHANGED && ++rounds < 20);
    if (v < 0 && numbered(i)) {
        h = hash_ins(i);
        same = find_value(table, i, h);
        if (same) {
            v = same->dst;
            if (i->dst2 >= 0) {
                repl[i->dst2] = same->dst2;
                du.uses[same->dst2] += du.uses[i->dst2];
            }
        } else {
            add_value(table, i, h);
        }
    }
    if (v >= 0) {
        du.uses[v] += du.uses[i->dst];
        repl[i->dst] = v;
        ir_remove(cur, i);
        return v;
    }
    if (i->dst >= 0) {
        du.def[i->dst] = i;
        du.blk[i->dst] = cur;
        find_bits(i);
        if (ubits(i->dst) == 0 && i->op != IR_PARAM && i->op != IR_PHI && i->dst2 < 0) {
            v = konst(i->ty, 0);
            repl[i->dst] = v;           /* the instruction itself is dead now */
            du.uses[v] += du.uses[i->dst];
            return v;
        }
        if (i->dst2 >= 0) {
            du.def[i->dst2] = i;
            du.blk[i->dst2] = cur;
        }
    }
    return i->dst;
}

static void replace_operand(int *v, void *ctx)
{
    (void)ctx;
    *v = leader(*v);
    if (fact[*v] >= 0)
        *v = fact[*v];
}

static void replace_leader(int *v, void *ctx)
{
    (void)ctx;
    *v = leader(*v);
}

static int *facts;                      /* vregs with an entry in fact[] */
static int nfacts, capfacts;

static void learn(int v, int k)
{
    if (fact[v] >= 0)
        return;
    if (nfacts == capfacts) {
        capfacts = capfacts ? capfacts * 2 : 64;
        facts = xrealloc(facts, (size_t)capfacts * sizeof *facts);
    }
    facts[nfacts++] = v;
    fact[v] = k;
}

/* b is reached only through one side of a branch: the condition is known. */
static void branch_facts(struct block *b)
{
    struct block *p;
    struct ins *t, *d;
    int c, taken;
    uint64_t k;

    if (b->npreds != 1)
        return;
    p = b->preds[0];
    t = p->last;
    if (t->op != IR_BR || t->t == t->f)
        return;
    taken = t->t == b;
    c = t->a;
    if (constant(c, &k))
        return;
    if (!taken)
        learn(c, konst(IT_I32, 0));
    else if (ubits(c) == 1)
        learn(c, konst(IT_I32, 1));
    d = du.def[c];
    if (d && ((d->op == IR_EQ && taken) || (d->op == IR_NE && !taken)) && constant(d->b, &k))
        learn(d->a, d->b);
}

static void visit_block(struct block *b)
{
    struct ins *i, *next;

    cur = b;
    enter_memory(b);
    branch_facts(b);
    for (i = b->first; i; i = next) {
        next = i->next;
        ir_uses(i, i->op == IR_PHI ? replace_leader : replace_operand, NULL);
        if (i->op == IR_STORE) {
            if (do_store(i))
                ir_remove(b, i);
            continue;
        }
        memory_effect(i);
        if (i->op == IR_MEMCPY && i->a == i->b && !(i->flags & INS_VOLATILE)) {
            ir_remove(b, i);
            continue;
        }
        if (i->op == IR_BR) {           /* x != 0 is x; x == 0 swaps the targets */
            struct ins *d;
            uint64_t k;
            while (((d = def_op(i->a, IR_EQ)) != NULL || (d = def_op(i->a, IR_NE)) != NULL)
                   && d->aty == IT_I32 && constant(d->b, &k) && k == 0) {
                if (d->op == IR_EQ) {
                    struct block *t = i->t;
                    i->t = i->f;
                    i->f = t;
                }
                i->a = d->a;
            }
        }
        if (i->dst >= 0)
            visit(i, i);
    }
    leave_memory(b);
}

void pass_value(struct ir_func *f)
{
    struct block *b;
    struct ins *i;
    int *mark, *fmark, k;

    fn = f;
    cfg_analyse(f);
    cap = 0;
    find_defs(f, &du);
    {
        struct defs first = du;
        int n = f->nvregs;
        grow();
        memcpy(du.def, first.def, (size_t)n * sizeof *du.def);
        memcpy(du.blk, first.blk, (size_t)n * sizeof *du.blk);
        memcpy(du.uses, first.uses, (size_t)n * sizeof *du.uses);
    }
    mem_analyse(f, &du);
    for (table_size = 64; table_size < (uint32_t)f->nvregs; table_size *= 2)
        ;
    table = NEWN(&tmpmem, struct entry *, table_size);
    leaves = NEWN(&tmpmem, struct entry *, table_size);
    at_exit = NEWN(&tmpmem, struct snapshot, cfg.n);
    mark = NEWN(&tmpmem, int, cfg.n);
    fmark = NEWN(&tmpmem, int, cfg.n);
    nadded = nfacts = 0;
    for (i = f->blocks->first; i->op == IR_PARAM; i = i->next)
        ;
    leaf_end = new_ins(irmem, IR_NOP);  /* a fixed point: the code around it may go */
    ir_insert_before(f->blocks, i, leaf_end);
    for (b = f->blocks; b;) {
        mark[b->rpo] = nadded;
        fmark[b->rpo] = nfacts;
        visit_block(b);
        if (b->domchild) {
            b = b->domchild;
            continue;
        }
        while (b) {
            leave_scope_values(mark[b->rpo]);
            while (nfacts > fmark[b->rpo])
                fact[facts[--nfacts]] = -1;
            if (b->domnext) {
                b = b->domnext;
                break;
            }
            b = b->idom;
        }
    }
    for (k = 0; k < cfg.n; k++)         /* arguments that come around loops */
        for (i = cfg.rpo[k]->first; i->op == IR_PHI; i = i->next)
            ir_uses(i, replace_leader, NULL);
}

/* ---- dead code -------------------------------------------------------- */

static int *worklist;
static int nwork;
static uint8_t *live;

static void need(int *v, void *ctx)
{
    (void)ctx;
    if (!live[*v]) {
        live[*v] = 1;
        worklist[nwork++] = *v;
    }
}

void pass_dce(struct ir_func *f)
{
    struct block *b;
    struct ins *i, *next;

    find_defs(f, &du);
    live = NEWN(&tmpmem, uint8_t, f->nvregs + 1);
    worklist = NEWN(&tmpmem, int, f->nvregs + 1);
    nwork = 0;
    for (b = f->blocks; b; b = b->next)
        for (i = b->first; i; i = i->next)
            if (!ir_is_pure(i) || i->op == IR_PARAM)
                ir_uses(i, need, NULL);
    while (nwork > 0) {
        i = du.def[worklist[--nwork]];
        if (i && ir_is_pure(i))
            ir_uses(i, need, NULL);
    }
    for (b = f->blocks; b; b = b->next)
        for (i = b->first; i; i = next) {
            next = i->next;
            if (ir_is_pure(i) && i->op != IR_PARAM && !(i->dst >= 0 && live[i->dst])
                && !(i->dst2 >= 0 && live[i->dst2]))
                ir_remove(b, i);
        }
}
