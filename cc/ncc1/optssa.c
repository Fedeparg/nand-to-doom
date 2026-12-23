/* Into and out of SSA form.
 * mem2reg: scalar slots whose address is only used to load and store them become
 * values; phis are placed on the iterated dominance frontier of the stores where the
 * slot is still live. */
#include <string.h>
#include "opt.h"

static struct ir_func *fn;
static struct defs du;
static int *index_of;                   /* slot -> variable number + 1, 0: stays in memory */
static int *slot_of;
static int nvars;

/* ---- which slots ------------------------------------------------------ */

struct use_ctx {
    struct ins *i;
    int *bad;
};

static void check_slot_use(int *v, void *ctx)
{
    struct use_ctx *c = ctx;
    struct ins *d = du.def[*v], *i = c->i;
    struct slot *s;

    if (!d || d->op != IR_SLOT)
        return;
    s = &fn->slots[d->slot];
    if ((i->op == IR_LOAD || i->op == IR_STORE) && v == &i->a && i->imm == 0 && d->imm == 0
        && i->mty == s->mty && !(i->flags & INS_VOLATILE))
        return;
    c->bad[d->slot] = 1;
}

static void find_variables(void)
{
    int *bad = NEWN(&tmpmem, int, fn->nslots + 1), k;
    struct block *b;
    struct use_ctx c;

    c.bad = bad;
    for (b = fn->blocks; b; b = b->next)
        for (c.i = b->first; c.i; c.i = c.i->next)
            ir_uses(c.i, check_slot_use, &c);
    index_of = NEWN(&tmpmem, int, fn->nslots + 1);
    slot_of = NEWN(&tmpmem, int, fn->nslots + 1);
    nvars = 0;
    for (k = 0; k < fn->nslots; k++) {
        struct slot *s = &fn->slots[k];
        if (bad[k] || s->mty == MT_NONE || s->is_volatile)
            continue;
        slot_of[nvars] = k;
        index_of[k] = ++nvars;
    }
}

/* Variable read or written by i, or -1. */
static int var_of(struct ins *i)
{
    struct ins *d;

    if ((i->op != IR_LOAD && i->op != IR_STORE) || !(d = du.def[i->a]) || d->op != IR_SLOT)
        return -1;
    return index_of[d->slot] - 1;
}

/* ---- phi placement ---------------------------------------------------- */

struct link {
    struct link *next;
    struct block *b;
};

static struct link **frontier;          /* by rpo number */

static void find_frontiers(void)
{
    int k, j;

    frontier = NEWN(&tmpmem, struct link *, cfg.n);
    for (k = 1; k < cfg.n; k++) {
        struct block *b = cfg.rpo[k];
        if (b->npreds < 2)
            continue;
        for (j = 0; j < b->npreds; j++) {
            struct block *r = b->preds[j];
            for (; r && r != b->idom; r = r->idom) {
                struct link *l = frontier[r->rpo];
                if (l && l->b == b)
                    continue;           /* b's entries are added in one go */
                l = NEW(&tmpmem, struct link);
                l->b = b;
                l->next = frontier[r->rpo];
                frontier[r->rpo] = l;
            }
        }
    }
}

/* Place phis for the variables that are live into some block. */
static void place_phis(void)
{
    int n = cfg.n, words = (nvars + 31) / 32, k, i, v, changed, sp;
    uint32_t *in = NEWN(&tmpmem, uint32_t, n * words), *def = NEWN(&tmpmem, uint32_t, n * words);
    uint32_t *any = NEWN(&tmpmem, uint32_t, words);
    struct block **work = NEWN(&tmpmem, struct block *, n + 1);
    int *has = NEWN(&tmpmem, int, n), *queued = NEWN(&tmpmem, int, n);
    struct link **defs = NEWN(&tmpmem, struct link *, nvars);

    for (k = 0; k < n; k++) {
        struct ins *p;
        uint32_t *g = in + k * words, *d = def + k * words;
        for (p = cfg.rpo[k]->first; p; p = p->next) {
            v = var_of(p);
            if (v < 0)
                continue;
            if (p->op == IR_LOAD) {
                if (!(d[v / 32] >> (v % 32) & 1))
                    g[v / 32] |= (uint32_t)1 << (v % 32);
            } else if (!(d[v / 32] >> (v % 32) & 1)) {
                struct link *l = NEW(&tmpmem, struct link);
                l->b = cfg.rpo[k];
                l->next = defs[v];
                defs[v] = l;
                d[v / 32] |= (uint32_t)1 << (v % 32);
            }
        }
    }
    do {                                /* liveness; in only grows */
        changed = 0;
        for (k = n - 1; k >= 0; k--) {
            struct ins *t = cfg.rpo[k]->last;
            uint32_t *g = in + k * words, *d = def + k * words;
            int s, ns = ir_nsuccs(t);
            for (s = 0; s < ns; s++) {
                uint32_t *o = in + ir_succ(t, s)->rpo * words;
                for (i = 0; i < words; i++) {
                    uint32_t x = o[i] & ~d[i] & ~g[i];
                    if (x) {
                        g[i] |= x;
                        changed = 1;
                    }
                }
            }
        }
    } while (changed);
    for (k = 0; k < n; k++)
        for (i = 0; i < words; i++)
            any[i] |= in[k * words + i];
    for (v = 0; v < nvars; v++) {
        struct link *l;
        if (!(any[v / 32] >> (v % 32) & 1))
            continue;
        sp = 0;
        for (l = defs[v]; l; l = l->next) {
            queued[l->b->rpo] = v + 1;
            work[sp++] = l->b;
        }
        while (sp > 0) {
            struct block *b = work[--sp];
            for (l = frontier[b->rpo]; l; l = l->next) {
                int r = l->b->rpo;
                struct ins *p;
                if (has[r] == v + 1 || !(in[r * words + v / 32] >> (v % 32) & 1))
                    continue;
                has[r] = v + 1;
                p = new_ins(irmem, IR_PHI);
                p->mty = fn->slots[slot_of[v]].mty;
                p->ty = (uint8_t)mt_itype(p->mty);
                p->dst = new_vreg(fn, p->ty);
                p->slot = v;            /* until renaming is done */
                p->loc = l->b->first->loc;
                p->x.phi = NEW(irmem, struct ir_phi);
                p->x.phi->n = l->b->npreds;
                p->x.phi->preds = l->b->preds;
                p->x.phi->args = NEWN(irmem, int, l->b->npreds + 1);
                ir_insert_before(l->b, l->b->first, p);
                if (queued[r] != v + 1) {
                    queued[r] = v + 1;
                    work[sp++] = l->b;
                }
            }
        }
    }
}

/* ---- renaming --------------------------------------------------------- */

static int *repl;                       /* loads replaced by a value; others map to themselves */
static int nrepl;
static int *current;                    /* value of each variable, -1: none yet */

struct undo {
    int var, old;
};
static struct undo *undo;
static int nundo, capundo;

static void set_current(int var, int v)
{
    if (nundo == capundo) {
        capundo = capundo ? capundo * 2 : 256;
        undo = xrealloc(undo, (size_t)capundo * sizeof *undo);
    }
    undo[nundo].var = var;
    undo[nundo++].old = current[var];
    current[var] = v;
}

static void replace_use(int *v, void *ctx)
{
    (void)ctx;
    if (*v < nrepl && repl[*v] >= 0)
        *v = repl[*v];
}

/* Reading a variable that was never written gives 0. */
static int undefined(int ty)
{
    struct block *b = fn->blocks;
    struct ins *p = b->first, *i;

    while (p->op == IR_PARAM)
        p = p->next;
    if (p->op == IR_CONST && p->ty == ty && p->imm == 0 && p->flags == 0 && p->slot == -2)
        return p->dst;
    i = new_ins(irmem, IR_CONST);
    i->ty = (uint8_t)ty;
    i->dst = new_vreg(fn, ty);
    i->slot = -2;                       /* marks our own */
    i->loc = b->first->loc;
    ir_insert_before(b, p, i);
    return i->dst;
}

static int value_of(int var)
{
    if (current[var] < 0)
        return undefined(mt_itype(fn->slots[slot_of[var]].mty));
    return current[var];
}

/* Narrow variables hold extended values; what is stored need not be. */
static int narrowed(struct block *b, struct ins *store)
{
    static const uint8_t op[] = {0, IR_SEXT8, IR_ZEXT8, IR_SEXT16, IR_ZEXT16};
    struct ins *i;

    if (store->mty < MT_S8 || store->mty > MT_U16)
        return store->b;
    i = store->b < du.cap ? du.def[store->b] : NULL;       /* a phi placed here is not in the table */
    if (i && i->op == IR_PARAM && i->mty == store->mty)
        return store->b;                /* a parameter of that type: the caller has extended it */
    i = new_ins(irmem, op[store->mty]);
    i->ty = IT_I32;
    i->dst = new_vreg(fn, IT_I32);
    i->a = store->b;
    i->loc = store->loc;
    ir_insert_before(b, store, i);
    return i->dst;
}

static void rename_block(struct block *b)
{
    struct ins *i, *next, *t;
    int v, k, n;

    for (i = b->first; i; i = next) {
        next = i->next;
        if (i->op == IR_PHI) {
            if (i->slot >= 0)
                set_current(i->slot, i->dst);
            continue;
        }
        v = var_of(i);
        ir_uses(i, replace_use, NULL);
        if (v < 0) {
            if (i->op == IR_SLOT && index_of[i->slot])
                ir_remove(b, i);
            continue;
        }
        if (i->op == IR_LOAD)
            repl[i->dst] = value_of(v);
        else
            set_current(v, narrowed(b, i));
        ir_remove(b, i);
    }
    t = b->last;
    n = ir_nsuccs(t);
    for (k = 0; k < n; k++) {
        struct block *s = ir_succ(t, k);
        int j;
        for (i = s->first; i->op == IR_PHI; i = i->next) {
            j = phi_index(i, b);
            if (i->slot >= 0)
                i->x.phi->args[j] = value_of(i->slot);
            else
                replace_use(&i->x.phi->args[j], NULL);
        }
    }
}

void pass_mem2reg(struct ir_func *f)
{
    struct block *b, *stop;
    int *mark, k;

    fn = f;
    f->ssa = 1;
    if (f->calls_setjmp)
        return;                         /* longjmp must find the variables in memory */
    find_defs(f, &du);
    find_variables();
    if (nvars == 0)
        return;
    cfg_analyse(f);
    find_frontiers();
    place_phis();
    nrepl = f->nvregs;
    repl = NEWN(&tmpmem, int, nrepl + 1);
    current = NEWN(&tmpmem, int, nvars + 1);
    mark = NEWN(&tmpmem, int, cfg.n);
    for (k = 0; k < nrepl; k++)
        repl[k] = -1;
    for (k = 0; k < nvars; k++)
        current[k] = -1;
    nundo = 0;
    stop = NULL;
    for (b = f->blocks; b != stop;) {   /* dominator tree, preorder */
        mark[b->rpo] = nundo;
        rename_block(b);
        if (b->domchild) {
            b = b->domchild;
            continue;
        }
        while (b) {
            while (nundo > mark[b->rpo]) {
                nundo--;
                current[undo[nundo].var] = undo[nundo].old;
            }
            if (b->domnext) {
                b = b->domnext;
                break;
            }
            b = b->idom;
        }
    }
    for (b = f->blocks; b; b = b->next) {
        struct ins *i;
        for (i = b->first; i; i = i->next)
            if (i->op == IR_PHI || i->slot == -2)
                i->slot = -1;
    }
}

/* ---- out of SSA ------------------------------------------------------- */

/* Copies for an edge out of a branch would also run when control goes the other way: they
 * get a block of their own, except on the way back to the start of a loop. */
static void split_edges(struct ir_func *f)
{
    struct block *b, *e;
    int k;

    cfg_analyse(f);
    for (b = f->blocks; b; b = b->next) {
        b->head = b->loop ? b->loop->header : NULL;
        b->is_head = b->head == b;
        if (b->is_head)
            b->head = b->loop->parent ? b->loop->parent->header : NULL;
    }
    for (b = f->blocks; b; b = b->next) {
        if (b->last->op != IR_BR || b->last->t == b->last->f)
            continue;
        for (k = 0; k < 2; k++) {
            struct block *s = k ? b->last->f : b->last->t;
            struct ins *i, *j;
            if (s->first->op != IR_PHI || s->rpo <= b->rpo)
                continue;
            e = opt_block(f, b, s->depth);
            e->rpo = cfg.n;             /* not looked at again */
            e->freq = s->freq < b->freq / 2 ? s->freq : b->freq / 2;
            e->head = s->is_head ? s->head : s->loop ? s->loop->header : NULL;
            j = new_ins(irmem, IR_JMP);
            j->t = s;
            j->loc = b->last->loc;
            ir_append(e, j);
            if (k)
                b->last->f = e;
            else
                b->last->t = e;
            for (i = s->first; i->op == IR_PHI; i = i->next) {
                int n = phi_index(i, b);
                /* the arrays of all phis may be one */
                if (n >= 0)
                    i->x.phi->preds[n] = e;
            }
        }
    }
}

/* x = phi(a, b) becomes t = a and t = b at the end of the predecessors and x = t here.
 * As t is new and nobody else reads it, neither the order of the copies nor critical
 * edges matter; the register allocator merges x, t, a and b where it can. */
void pass_out_of_ssa(struct ir_func *f)
{
    struct block *b;
    struct ins *i, *c;
    int k;

    split_edges(f);
    for (b = f->blocks; b; b = b->next)
        for (i = b->first; i->op == IR_PHI; i = i->next) {
            struct ir_phi *p = i->x.phi;
            int t = new_vreg(f, i->ty);
            for (k = 0; k < p->n; k++) {
                c = new_ins(irmem, IR_COPY);
                c->ty = i->ty;
                c->dst = t;
                c->a = p->args[k];
                c->loc = p->preds[k]->last->loc;
                ir_insert_before(p->preds[k], p->preds[k]->last, c);
            }
            i->op = IR_COPY;
            i->mty = MT_NONE;
            i->a = t;
            i->x.phi = NULL;
        }
    f->ssa = 0;
}
