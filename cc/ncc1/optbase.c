/* Where constants and addresses are computed. They sit in the entry block as leaves and
 * instruction selection computes them again at every use. When that costs more than
 * computing them once, typically before a loop, this pass gives them a register: a copy
 * of the leaf at the best place in the dominator tree, which the uses refer to.
 * Addresses inside the same object share a register. Runs last, on lowered SSA: value
 * numbering would undo it. If registers run out, the allocator recomputes the copies. */
#include <stdlib.h>
#include <string.h>
#include "opt.h"

static struct ir_func *fn;
static struct defs du;

struct use {
    struct use *next;
    struct block *blk;
    struct ins *i;
    int *v;                             /* the operand */
    uint32_t off;                       /* distance from the base */
    int cost;                           /* instructions saved if the base is in a register */
    int64_t place;                      /* offset in the symbol that is accessed, or -1 */
    int shared;                         /* a second one in the same block is free anyway */
};

struct base {
    struct base *next;
    struct ins *leaf;                   /* the first member */
    struct symbol *sym;
    uint32_t imm;
    struct use *uses;
    int nuses;
};

static struct base **by_hash;
static struct use **last;               /* by vreg: newest use, to find those in one block */
static struct base **base_of;           /* by vreg of leaf */
static uint32_t *own;                   /* by rpo: cost of the uses in and below a block */
static int *stamp;
static uint8_t *cover;
static int round_no;
static int64_t *access_off;             /* see ir_access_offsets() */

static int fits12(uint32_t k)
{
    return k + 2048u < 4096u;
}

static int li_cost(uint32_t k)
{
    return k == 0 ? 0 : fits12(k) || (k & 0xfff) == 0 ? 1 : 2;
}

static int *branches;                   /* by vreg: uses as the condition of a branch */

static int fused(const struct ins *c)   /* see analyse() in isel.c */
{
    return du.uses[c->dst] > 0 && branches[c->dst] == du.uses[c->dst];
}

/* What instruction selection spends on constant k as operand v of i. */
static int const_cost(struct ins *i, const int *v, uint32_t k)
{
    int right = v == &i->b, n = li_cost(k), pow2 = !(k & (k - 1));

    switch (i->op) {
    case IR_ADD: case IR_AND: case IR_OR: case IR_XOR:
        return fits12(k) ? 0 : n;
    case IR_SUB:
        return right && fits12(0u - k) ? 0 : n;
    case IR_MUL:
        return pow2 ? 0 : n;
    case IR_SHL: case IR_SHRS: case IR_SHRU:
        return right ? 0 : n;
    case IR_DIVU:
        return right && pow2 ? 0 : n;
    case IR_REMU:
        return right && pow2 && fits12(k - 1) ? 0 : n;
    case IR_EQ: case IR_NE:
        return !fused(i) && fits12(0u - k) ? 0 : n;
    case IR_LTS: case IR_LTU:
        return !fused(i) && right && fits12(k) ? 0 : n;
    case IR_LES: case IR_LEU:
        return !fused(i) && right && fits12(k + 1) && k != 0x7fffffffu && k != 0xffffffffu ? 0 : n;
    case IR_LOAD: case IR_SWITCH: case IR_BR: case IR_MEMCPY: case IR_MEMZERO:
        return 0;
    case IR_STORE:
        return right ? n : 0;
    case IR_PHI: case IR_CALL: case IR_RET: case IR_COPY:
        return n > 1 ? n - 1 : 0;
    default:
        return n;
    }
}

static struct base *find_base(struct ins *leaf)
{
    struct base *g, **h;
    uint32_t imm = (uint32_t)(leaf->imm & 0xffffffffu);

    if (base_of[leaf->dst])
        return base_of[leaf->dst];
    h = &by_hash[(leaf->op == IR_SYM ? leaf->sym->name ? leaf->sym->name->hash : 7u : imm) & 63];
    for (g = *h; g; g = g->next)
        if (leaf->op == IR_SYM && g->sym == leaf->sym && imm - g->imm + 1024u < 2048u)
            break;
    if (!g) {
        g = NEW(&tmpmem, struct base);
        g->leaf = leaf;
        g->sym = leaf->op == IR_SYM ? leaf->sym : NULL;
        g->imm = imm;
        g->next = *h;
        *h = g;
    }
    base_of[leaf->dst] = g;
    return g;
}

struct ctx {
    struct ins *i;
    struct block *b;
};

static struct base **order;             /* bases in order of appearance */
static int norder, caporder;

static void add_use(int *v, struct ins *i, struct block *b)
{
    struct ins *d = du.def[*v];
    struct base *g;
    struct use *u;
    int cost, shared = 0;
    uint32_t off = 0;
    int64_t place = -1;

    if (!d || (d->op != IR_CONST && d->op != IR_SYM))
        return;
    if (d->op == IR_CONST) {
        cost = const_cost(i, v, (uint32_t)(d->imm & 0xffffffffu));
        shared = i->op != IR_PHI && i->op != IR_CALL && i->op != IR_RET;
        if (cost == 0)
            return;
        g = find_base(d);
    } else {
        g = find_base(d);
        off = (uint32_t)(d->imm & 0xffffffffu) - g->imm;
        if ((i->op == IR_LOAD || i->op == IR_STORE) && v == &i->a) {
            if (!fits12(off + (uint32_t)(i->imm & 0xffffffffu)))
                return;
            cost = 1;
            place = (int64_t)((d->imm + i->imm) & 0xffffffffu);
        } else {
            cost = off ? 1 : 2;
            shared = 1;
            if (i->op == IR_ADD && access_off[i->dst] >= 0) {
                cost = off ? 0 : 1;     /* %hi here, %lo in the accesses */
                shared = 0;
                place = (int64_t)((d->imm + (uint64_t)access_off[i->dst]) & 0xffffffffu);
            }
            if (i->op == IR_PHI || i->op == IR_CALL || i->op == IR_RET)
                cost = 1;
        }
    }
    if (shared && last[*v] && last[*v]->blk == b && last[*v]->shared)
        cost = 0;
    u = NEW(&tmpmem, struct use);
    u->blk = b;
    u->i = i;
    u->v = v;
    u->off = off;
    u->cost = cost;
    u->place = place;
    u->shared = shared;
    if (shared)
        last[*v] = u;
    if (!g->uses) {
        if (norder == caporder) {
            caporder = caporder ? caporder * 2 : 64;
            order = xrealloc(order, (size_t)caporder * sizeof *order);
        }
        order[norder++] = g;
    }
    u->next = g->uses;
    g->uses = u;
    g->nuses++;
}

static void see_use(int *v, void *ctx)
{
    struct ctx *c = ctx;

    add_use(v, c->i, c->b);
}

/* The copy goes before the first instruction of b that needs it, or to the end of b. */
static int place(struct base *g, struct block *b, int hi)
{
    struct ins *c = new_ins(irmem, hi ? IR_HI : IR_COPY), *pos = b->last, *i;
    struct use *u;

    for (i = b->first; i != b->last && pos == b->last; i = i->next) {
        if (i->op == IR_PHI)
            continue;
        for (u = g->uses; u; u = u->next)
            if (u->i == i) {
                pos = i;
                break;
            }
    }
    if (pos == b->last && pos->op == IR_BR && pos->prev && pos->prev->dst == pos->a
        && pos->prev->op >= IR_EQ && pos->prev->op <= IR_LEU)
        pos = pos->prev;                /* do not come between comparison and branch */
    c->ty = IT_I32;
    c->dst = new_vreg(fn, IT_I32);
    if (hi) {
        c->sym = g->sym;
        c->imm = (uint64_t)g->uses->place;
    } else {
        c->a = g->leaf->dst;
    }
    c->loc = pos->loc;
    ir_insert_before(b, pos, c);
    return c->dst;
}

static void handle(struct base *g)
{
    int n = g->sym ? 2 : li_cost(g->imm), highest = 0, k, any = 0, hi = g->sym != NULL;
    int *reg;
    struct use *u;
    struct block *b;

    for (u = g->uses; u; u = u->next)   /* the high part is enough for a single address */
        hi &= u->place >= 0 && u->place == g->uses->place;
    if (hi) {
        n = 1;
        for (u = g->uses; u; u = u->next)
            u->cost = 1;
    }

    round_no++;
    for (u = g->uses; u; u = u->next) {
        for (b = u->blk; b && stamp[b->rpo] != round_no; b = b->idom) {
            stamp[b->rpo] = round_no;
            own[b->rpo] = 0;
            cover[b->rpo] = 0;
        }
        own[u->blk->rpo] += (uint32_t)u->cost * u->blk->freq;
        if (u->blk->rpo > highest)
            highest = u->blk->rpo;
    }
    for (k = highest; k >= 0; k--) {    /* dominators come first in this order */
        uint32_t here;
        if (stamp[k] != round_no)
            continue;
        b = cfg.rpo[k];
        here = (uint32_t)n * b->freq;
        if (own[k] > here) {
            own[k] = here;
            cover[k] = 1;
            any = 1;
        }
        if (b->idom)
            own[b->idom->rpo] += own[k];
    }
    if (!any)
        return;
    reg = NEWN(&tmpmem, int, highest + 1);
    for (u = g->uses; u; u = u->next) {
        struct block *top = NULL;
        for (b = u->blk; b; b = b->idom)
            if (cover[b->rpo])
                top = b;
        if (!top)
            continue;
        if (!reg[top->rpo])
            reg[top->rpo] = place(g, top, hi) + 1;
        if ((u->i->op == IR_LOAD || u->i->op == IR_STORE) && u->v == &u->i->a) {
            u->i->imm = hi ? (uint64_t)u->place : (u->i->imm + u->off) & 0xffffffffu;
            u->i->sym = hi ? g->sym : NULL;
            *u->v = reg[top->rpo] - 1;
        } else if (hi) {                /* indexed: the address comes second */
            if (u->v == &u->i->a)
                u->i->a = u->i->b;
            u->i->b = reg[top->rpo] - 1;
        } else if (u->off == 0) {
            *u->v = reg[top->rpo] - 1;
        } else if (u->i->op != IR_PHI) {
            struct ins *a = new_ins(irmem, IR_ADD), *c = new_ins(irmem, IR_CONST);
            c->ty = a->ty = IT_I32;
            c->imm = u->off;
            c->dst = new_vreg(fn, IT_I32);
            a->a = reg[top->rpo] - 1;
            a->b = c->dst;
            a->dst = new_vreg(fn, IT_I32);
            c->loc = a->loc = u->i->loc;
            ir_insert_before(u->blk, u->i, c);
            ir_insert_before(u->blk, u->i, a);
            *u->v = a->dst;
        }
    }
}

void pass_bases(struct ir_func *f)
{
    struct ctx c;
    int k;

    fn = f;
    make_preheaders(f);
    estimate_frequencies();
    find_defs(f, &du);
    access_off = ir_access_offsets(f, &tmpmem);
    by_hash = NEWN(&tmpmem, struct base *, 64);
    last = NEWN(&tmpmem, struct use *, f->nvregs + 1);
    base_of = NEWN(&tmpmem, struct base *, f->nvregs + 1);
    own = NEWN(&tmpmem, uint32_t, cfg.n);
    stamp = NEWN(&tmpmem, int, cfg.n);
    cover = NEWN(&tmpmem, uint8_t, cfg.n);
    round_no = 0;
    norder = 0;
    branches = NEWN(&tmpmem, int, f->nvregs + 1);
    for (k = 0; k < cfg.n; k++)
        if (cfg.rpo[k]->last->op == IR_BR)
            branches[cfg.rpo[k]->last->a]++;
    for (k = 0; k < cfg.n; k++) {
        c.b = cfg.rpo[k];
        for (c.i = c.b->first; c.i; c.i = c.i->next) {
            if (c.i->op == IR_PHI) {
                struct ir_phi *p = c.i->x.phi;
                int j;
                for (j = 0; j < p->n; j++)
                    add_use(&p->args[j], c.i, p->preds[j]);
                continue;
            }
            ir_uses(c.i, see_use, &c);
        }
    }
    for (k = 0; k < norder; k++)
        handle(order[k]);
}
