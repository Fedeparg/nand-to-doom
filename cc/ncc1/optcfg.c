/* Control-flow analyses and clean-up: reverse postorder, dominators, natural
 * loops; removal of trivial blocks, jump threading, loop rotation. */
#include <string.h>
#include "opt.h"

struct cfg cfg;

/* ---- analyses --------------------------------------------------------- */

static void number_blocks(struct ir_func *f)
{
    struct block **stack = NEWN(&tmpmem, struct block *, f->nblocks + 1), *b;
    int *next = NEWN(&tmpmem, int, f->nblocks + 1);
    int sp = 0, n = f->nblocks;

    cfg.n = n;
    cfg.rpo = NEWN(&tmpmem, struct block *, n + 1);
    for (b = f->blocks; b; b = b->next) {
        b->rpo = -1;
        b->idom = b->domchild = b->domnext = NULL;
        b->loop = NULL;
    }
    stack[sp++] = f->blocks;
    f->blocks->rpo = 0;
    while (sp > 0) {
        b = stack[sp - 1];
        /* last successor first: the first one then follows b directly in the order */
        if (next[b->id] < ir_nsuccs(b->last)) {
            struct block *s = ir_succ(b->last, ir_nsuccs(b->last) - 1 - next[b->id]++);
            if (s->rpo < 0) {
                s->rpo = 0;
                stack[sp++] = s;
            }
        } else {
            sp--;
            b->rpo = --n;
            cfg.rpo[n] = b;
        }
    }
}

static void find_dominators(void)
{
    int k, j, changed, clock = 0;
    struct block *b;

    cfg.rpo[0]->idom = cfg.rpo[0];
    do {
        changed = 0;
        for (k = 1; k < cfg.n; k++) {
            struct block *d = NULL;
            b = cfg.rpo[k];
            for (j = 0; j < b->npreds; j++) {
                struct block *p = b->preds[j];
                if (!p->idom)
                    continue;
                if (!d) {
                    d = p;
                    continue;
                }
                while (d != p) {
                    while (d->rpo > p->rpo)
                        d = d->idom;
                    while (p->rpo > d->rpo)
                        p = p->idom;
                }
            }
            if (b->idom != d) {
                b->idom = d;
                changed = 1;
            }
        }
    } while (changed);
    cfg.rpo[0]->idom = NULL;
    for (k = cfg.n - 1; k > 0; k--) {   /* backwards: lists end up in ascending order */
        b = cfg.rpo[k];
        b->domnext = b->idom->domchild;
        b->idom->domchild = b;
    }
    for (b = cfg.rpo[0]; b;) {          /* walk the tree */
        b->domin = clock++;
        if (b->domchild) {
            b = b->domchild;
            continue;
        }
        while (b) {
            b->domout = clock++;
            if (b->domnext) {
                b = b->domnext;
                break;
            }
            b = b->idom;
        }
    }
}

int dominates(const struct block *a, const struct block *b)
{
    return a->domin <= b->domin && b->domout <= a->domout;
}

int in_loop(const struct block *b, const struct loop *l)
{
    const struct loop *k;

    for (k = b->loop; k; k = k->parent)
        if (k == l)
            return 1;
    return 0;
}

static void find_loops(void)
{
    struct block **work = NEWN(&tmpmem, struct block *, cfg.n + 1);
    struct loop **tail = &cfg.loops, *l;
    int k, j, n;

    cfg.loops = NULL;
    cfg.irreducible = 0;
    for (k = cfg.n - 1; k >= 0; k--) {  /* inner headers come later in the order */
        struct block *h = cfg.rpo[k];
        n = 0;
        for (j = 0; j < h->npreds; j++) {
            struct block *p = h->preds[j];
            if (p->rpo < h->rpo)
                continue;
            if (dominates(h, p))
                work[n++] = p;
            else
                cfg.irreducible = 1;
        }
        if (n == 0)
            continue;
        l = NEW(&tmpmem, struct loop);
        l->header = h;
        while (n > 0) {
            struct block *b = work[--n];
            struct loop *in = b->loop;
            while (in && in->parent)
                in = in->parent;
            if (in == l)
                continue;
            if (in) {                   /* a loop found before: skip to its header */
                in->parent = l;
                b = in->header;
            } else {
                b->loop = l;
            }
            if (b == h)
                continue;
            for (j = 0; j < b->npreds; j++)
                if (n < cfg.n)
                    work[n++] = b->preds[j];
                else
                    ice("loop work list");
        }
        if (!h->loop)
            h->loop = l;
        *tail = l;
        tail = &l->next;
    }
    for (k = 0; k < cfg.n; k++)
        for (l = cfg.rpo[k]->loop; l; l = l->parent)
            l->nblocks++;
    for (l = cfg.loops; l; l = l->next) {
        struct loop *p;
        for (p = l; p; p = p->parent)
            l->depth++;
    }
    if (!cfg.irreducible)
        for (k = 0; k < cfg.n; k++)
            cfg.rpo[k]->depth = cfg.rpo[k]->loop ? cfg.rpo[k]->loop->depth : 0;
}

void cfg_analyse(struct ir_func *f)
{
    number_blocks(f);
    find_dominators();
    find_loops();
}

/* A guess of how likely the edge to s is, compared to the other ways out of b:
 * leaving the function early and equality with a constant are the exception. */
static uint32_t edge_weight(struct block *b, struct block *s, int k)
{
    struct ins *t = b->last, *c = t->prev, *i;
    uint32_t w = 8;
    int n = 0;

    if (t->op != IR_BR)
        return w;
    if (s->last->op == IR_TRAP)
        return 0;
    for (i = s->first; i && n < 12; i = i->next)
        n += i->op != IR_CONST && i->op != IR_PHI;
    if (s->last->op == IR_RET && n < 12)
        w = 3;
    if (c && c->dst == t->a && (c->op == IR_EQ || c->op == IR_NE) && (c->op == IR_EQ) == (k == 0))
        w /= 2;
    return w;
}

/* Static estimate of how often blocks run: loops run 8 times, paths into a trap
 * never, edge_weight() tells about other branches. Needs cfg_analyse(). */
void estimate_frequencies(void)
{
    uint32_t *local;                    /* relative to the loop's header, 4096 = 1 */
    int k, j;

    local = NEWN(&tmpmem, uint32_t, cfg.n);
    local[0] = 4096;
    for (k = 0; k < cfg.n; k++) {
        struct block *b = cfg.rpo[k];
        int n = ir_nsuccs(b->last);
        uint32_t inside = 0;
        uint32_t w;
        if (b->loop && b->loop->header == b)
            local[k] = 4096;
        else if (local[k] < 16)
            local[k] = 16;
        else if (local[k] > 4096)
            local[k] = 4096;
        for (j = 0; j < n; j++)
            if (!b->loop || in_loop(ir_succ(b->last, j), b->loop))
                inside += edge_weight(b, ir_succ(b->last, j), j);
        for (j = 0; j < n; j++) {
            struct block *s = ir_succ(b->last, j);
            if (s->rpo <= k)
                continue;
            if (!b->loop || in_loop(s, b->loop)) {
                w = inside ? local[k] * edge_weight(b, s, j) / inside : 0;
            } else {                    /* leaving loops: as often as they are entered */
                struct loop *l = b->loop;
                while (l->parent && !in_loop(s, l->parent))
                    l = l->parent;
                w = 4096;
                if (l->header->idom)
                    w = local[l->header->idom->rpo];
            }
            local[s->rpo] += w;
        }
    }
    for (k = 0; k < cfg.n; k++) {
        int d = cfg.rpo[k]->depth;
        cfg.rpo[k]->freq = ((local[k] >> 4) + (local[k] < 16)) << 3 * (d > 4 ? 4 : d);
    }
}

void pass_frequencies(struct ir_func *f)
{
    cfg_analyse(f);
    estimate_frequencies();
}

/* ---- editing ---------------------------------------------------------- */

/* A new block after another one in the layout. The caller fills it. */
struct block *opt_block(struct ir_func *f, struct block *after, int depth)
{
    struct block *b = NEW(irmem, struct block);

    b->id = f->nblocks++;
    b->depth = depth;
    b->rpo = -1;
    b->next = after->next;
    after->next = b;
    if (f->lastb == after)
        f->lastb = b;
    return b;
}

void set_jump(struct ins *term, struct block *t)
{
    term->op = IR_JMP;
    term->a = term->b = -1;
    term->aty = IT_VOID;
    term->t = t;
    term->f = NULL;
    term->x.sw = NULL;
}

/* Edges of b to 'from' go to 'to' instead. */
void retarget(struct block *b, struct block *from, struct block *to)
{
    struct ins *t = b->last;
    int k;

    if (t->t == from)
        t->t = to;
    if (t->f == from)
        t->f = to;
    if (t->op == IR_SWITCH)
        for (k = 0; k < t->x.sw->n; k++)
            if (t->x.sw->cases[k].blk == from)
                t->x.sw->cases[k].blk = to;
    if (t->op == IR_BR && t->t == t->f)
        set_jump(t, t->t);
}

int phi_index(const struct ins *phi, const struct block *pred)
{
    int k;

    for (k = 0; k < phi->x.phi->n; k++)
        if (phi->x.phi->preds[k] == pred)
            return k;
    return -1;
}

/* One more argument. The arrays are replaced: the old ones may be shared. */
void phi_add(struct ins *phi, struct block *pred, int v)
{
    struct ir_phi *p = phi->x.phi;
    int *args = NEWN(irmem, int, p->n + 1);
    struct block **preds = NEWN(irmem, struct block *, p->n + 1);

    if (p->n) {
        memcpy(args, p->args, (size_t)p->n * sizeof *args);
        memcpy(preds, p->preds, (size_t)p->n * sizeof *preds);
    }
    args[p->n] = v;
    preds[p->n++] = pred;
    p->args = args;
    p->preds = preds;
}

static void phi_set_pred(struct ins *phi, int k, struct block *pred)
{
    struct ir_phi *p = phi->x.phi;
    struct block **preds = NEWN(irmem, struct block *, p->n);

    memcpy(preds, p->preds, (size_t)p->n * sizeof *preds);
    preds[k] = pred;
    p->preds = preds;
}

struct ins *ins_copy(struct ins *i)
{
    struct ins *n = NEW(irmem, struct ins);

    *n = *i;
    n->prev = n->next = NULL;
    if (i->op == IR_CALL) {
        struct ir_call *c = NEW(irmem, struct ir_call);
        *c = *i->x.call;
        c->args = NEWN(irmem, int, c->nargs + 1);
        if (c->nargs)
            memcpy(c->args, i->x.call->args, (size_t)c->nargs * sizeof *c->args);
        n->x.call = c;
    } else if (i->op == IR_PHI) {
        struct ir_phi *p = NEW(irmem, struct ir_phi);
        *p = *i->x.phi;
        p->args = NEWN(irmem, int, p->n + 1);
        p->preds = NEWN(irmem, struct block *, p->n + 1);
        memcpy(p->args, i->x.phi->args, (size_t)p->n * sizeof *p->args);
        memcpy(p->preds, i->x.phi->preds, (size_t)p->n * sizeof *p->preds);
        n->x.phi = p;
    } else if (i->op == IR_SWITCH) {
        struct ir_switch *s = NEW(irmem, struct ir_switch);
        s->n = i->x.sw->n;
        s->cases = NEWN(irmem, struct ir_case, s->n + 1);
        memcpy(s->cases, i->x.sw->cases, (size_t)s->n * sizeof *s->cases);
        n->x.sw = s;
    }
    return n;
}

/* ---- definitions ------------------------------------------------------ */

static void count_use(int *v, void *ctx)
{
    struct defs *d = ctx;

    d->uses[*v]++;
}

void find_defs(struct ir_func *f, struct defs *d)
{
    find_defs_room(f, d, f->nvregs + 1);
}

/* The same, with room for n vregs. */
void find_defs_room(struct ir_func *f, struct defs *d, int n)
{
    uint8_t *many = NEWN(&tmpmem, uint8_t, f->nvregs + 1);
    struct block *b, **blk;
    struct ins *i, **def;
    int k, v, *uses;

    d->cap = f->nvregs;
    d->def = def = NEWN(&tmpmem, struct ins *, n);
    d->blk = blk = NEWN(&tmpmem, struct block *, n);
    d->uses = uses = NEWN(&tmpmem, int, n);
    for (b = f->blocks; b; b = b->next)
        for (i = b->first; i; i = i->next) {
            for (k = 0, v = i->dst; k < 2 && v >= 0; k++, v = i->dst2) {
                def[v] = many[v] ? NULL : i;
                blk[v] = many[v] ? NULL : b;
                many[v] = 1;
            }
            if (i->a >= 0)              /* ir_uses(), in line */
                uses[i->a]++;
            if (i->b >= 0)
                uses[i->b]++;
            if (i->op == IR_CALL || i->op == IR_PHI) {
                int nargs = i->op == IR_CALL ? i->x.call->nargs : i->x.phi->n;
                const int *args = i->op == IR_CALL ? i->x.call->args : i->x.phi->args;
                for (k = 0; k < nargs; k++)
                    uses[args[k]]++;
            }
        }
}

/* ---- clean-up --------------------------------------------------------- */

static struct ir_func *fn;
static struct defs du;
static int changed;
static int known;                       /* du is filled in: many functions never need it */

static void need_defs(void)
{
    if (!known)
        find_defs(fn, &du);
    known = 1;
}

static void add_arg(struct ins *phi, struct block *p, int v)
{
    phi_add(phi, p, v);
    if (known)
        du.uses[v]++;                       /* never too low, whatever is removed */
}

/* Give s the phi arguments for a new edge from p, equal to those from q. Fails
 * (without changes) if there is an edge from p already with other values. */
static int copy_edge(struct block *s, struct block *q, struct block *p)
{
    struct ins *i;
    int k;

    if (s->first->op != IR_PHI)
        return 1;
    k = phi_index(s->first, p);
    if (k >= 0) {
        for (i = s->first; i->op == IR_PHI; i = i->next)
            if (i->x.phi->args[phi_index(i, p)] != i->x.phi->args[phi_index(i, q)])
                return 0;
        return 1;
    }
    for (i = s->first; i->op == IR_PHI; i = i->next)
        add_arg(i, p, i->x.phi->args[phi_index(i, q)]);
    return 1;
}

/* Is edge p -> b in place (not removed by an earlier step)? */
static int has_edge(struct block *p, struct block *b)
{
    int k, n = ir_nsuccs(p->last);

    for (k = 0; k < n; k++)
        if (ir_succ(p->last, k) == b)
            return 1;
    return 0;
}

/* b contains only a jump: its predecessors go straight to the target. */
static void skip_empty(struct block *b)
{
    struct block *s = b->last->t;
    int k;

    if (b == fn->blocks || s == b || b->first != b->last)
        return;
    for (k = 0; k < b->npreds; k++) {
        struct block *p = b->preds[k];
        if (p == b || !has_edge(p, b))
            continue;
        if (copy_edge(s, b, p)) {
            retarget(p, b, s);
            changed = 1;
        }
    }
}

/* b holds only phis and a jump to s, and only the phis of s for that edge read them:
 * the predecessors of b can go to s directly. */
static void skip_phis(struct block *b)
{
    struct block *s = b->last->t;
    struct ins *i, *j;
    int k, n = 0, used = 0;

    if (b == fn->blocks || s == b || b->first->op != IR_PHI || s->first->op != IR_PHI)
        return;
    need_defs();
    for (i = b->first; i->op == IR_PHI; i = i->next)
        n += du.uses[i->dst];
    if (i != b->last)
        return;
    for (j = s->first; j->op == IR_PHI; j = j->next) {
        struct ins *d = du.def[j->x.phi->args[phi_index(j, b)]];
        used += d && d->op == IR_PHI && du.blk[d->dst] == b;
    }
    if (n != used)
        return;
    for (k = 0; k < b->npreds; k++)
        if (b->preds[k] == b || !has_edge(b->preds[k], b) || phi_index(s->first, b->preds[k]) >= 0)
            return;
    for (j = s->first; j->op == IR_PHI; j = j->next) {
        int v = j->x.phi->args[phi_index(j, b)];
        struct ins *d = du.def[v];
        for (k = 0; k < b->npreds; k++) {
            struct block *p = b->preds[k];
            add_arg(j, p, d && d->op == IR_PHI && du.blk[v] == b ? d->x.phi->args[phi_index(d, p)] : v);
        }
    }
    for (k = 0; k < b->npreds; k++)
        retarget(b->preds[k], b, s);
    changed = 1;
}

static int constant(int v, uint32_t *k)
{
    struct ins *d = du.def[v];

    if (!d || d->op != IR_CONST || d->ty != IT_I32)
        return 0;
    *k = (uint32_t)(d->imm & 0xffffffffu);
    return 1;
}

/* The value v has when control comes from p, if v is computed in b by a phi or a
 * comparison of one with a constant. */
static int value_from(struct block *b, struct block *p, int v, uint32_t *k)
{
    struct ins *d = du.def[v];
    uint32_t x, y;

    if (constant(v, k))
        return 1;
    if (!d || du.blk[v] != b)
        return 0;
    if (d->op == IR_PHI)
        return constant(d->x.phi->args[phi_index(d, p)], k);
    if ((d->op == IR_EQ || d->op == IR_NE) && d->aty == IT_I32 && value_from(b, p, d->a, &x)
        && value_from(b, p, d->b, &y)) {
        *k = d->op == IR_EQ ? x == y : x != y;
        return 1;
    }
    return 0;
}

/* b only decides a branch on a phi: predecessors that bring a constant know the way.
 * Its values may be read in b and by phis of the successors for the edges from b. */
static void thread_jump(struct block *b)
{
    struct ins *i, *j;
    int k, m, n = 0, inside = 0;

    if (b == fn->blocks || b->last->op != IR_BR || b->first->op != IR_PHI || b->npreds < 2)
        return;
    need_defs();
    for (i = b->first; i != b->last; i = i->next) {
        if (i->op != IR_PHI && i->op != IR_EQ && i->op != IR_NE && i->op != IR_CONST)
            return;
        n += du.uses[i->dst];
    }
    for (i = b->first; i; i = i->next) {
        if (i->op == IR_PHI) {
            for (k = 0; k < i->x.phi->n; k++) {
                int v = i->x.phi->args[k];
                inside += du.blk[v] == b && i->x.phi->preds[k] == b;
            }
            continue;
        }
        inside += (i->a >= 0 && du.blk[i->a] == b) + (i->b >= 0 && du.blk[i->b] == b);
    }
    for (m = 0; m < 2; m++)
        for (j = ir_succ(b->last, m)->first; j->op == IR_PHI; j = j->next) {
            int v = j->x.phi->args[phi_index(j, b)];
            if (du.blk[v] == b && du.def[v]->op == IR_PHI)
                inside++;
        }
    if (n != inside)
        return;
    for (k = 0; k < b->npreds; k++) {
        struct block *p = b->preds[k], *t;
        uint32_t c;
        if (p == b || !has_edge(p, b) || !value_from(b, p, b->last->a, &c))
            continue;
        t = c ? b->last->t : b->last->f;
        if (t == b || (t->first->op == IR_PHI && phi_index(t->first, p) >= 0) || has_edge(p, t))
            continue;
        for (j = t->first; j->op == IR_PHI; j = j->next) {
            int v = j->x.phi->args[phi_index(j, b)];
            struct ins *d = du.def[v];
            add_arg(j, p, du.blk[v] == b && d->op == IR_PHI ? d->x.phi->args[phi_index(d, p)] : v);
        }
        retarget(p, b, t);
        changed = 1;
    }
}

/* b ends in a jump to s, whose only predecessor it is: make them one. */
static int join(struct block *b)
{
    struct block *s = b->last->t;
    struct ins *i, *j;
    int k, n;

    if (b->last->op != IR_JMP || s == b || s->npreds != 1 || s == fn->blocks || s->preds[0] != b)
        return 0;
    for (i = s->first; i->op == IR_PHI; i = i->next) {
        int v = i->x.phi->args[0];
        i->op = IR_COPY;
        i->mty = MT_NONE;
        i->x.phi = NULL;
        i->a = v;
    }
    n = ir_nsuccs(s->last);
    for (k = 0; k < n; k++) {
        struct block *t = ir_succ(s->last, k);
        int m;
        for (j = t->first; j->op == IR_PHI; j = j->next)
            if ((m = phi_index(j, s)) >= 0)
                phi_set_pred(j, m, b);
        for (m = 0; m < t->npreds; m++)
            if (t->preds[m] == s)
                t->preds[m] = b;
    }
    ir_remove(b, b->last);
    s->first->prev = b->last;
    if (b->last)
        b->last->next = s->first;
    else
        b->first = s->first;
    b->last = s->last;
    s->first = s->last = new_ins(irmem, IR_TRAP);       /* unreachable now */
    s->npreds = 0;
    if (s->depth > b->depth)
        b->depth = s->depth;
    changed = 1;
    return 1;
}

static void constant_branch(struct block *b)
{
    struct ins *t = b->last;
    uint32_t k;
    int j;

    if (t->op != IR_BR && t->op != IR_SWITCH)
        return;
    if (!t->prev || t->prev->dst != t->a || t->prev->op == IR_CONST)
        need_defs();                    /* else t->a is computed right here, not a constant */

    if (t->op == IR_BR && t->t == t->f) {
        set_jump(t, t->t);
        changed = 1;
    } else if (!known) {
        return;
    } else if (t->op == IR_BR && constant(t->a, &k)) {
        set_jump(t, k ? t->t : t->f);
        changed = 1;
    } else if (t->op == IR_SWITCH) {
        struct block *to = t->t;
        if (!constant(t->a, &k))
            return;
        for (j = 0; j < t->x.sw->n; j++)
            if (t->x.sw->cases[j].val == k)
                to = t->x.sw->cases[j].blk;
        set_jump(t, to);
        changed = 1;
    }
}

void pass_cfg(struct ir_func *f)
{
    struct block *b;
    int rounds = 0, any;

    fn = f;
    known = 0;
    do {
        changed = 0;
        for (b = f->blocks; b; b = b->next)
            constant_branch(b);
        if (changed)
            ir_cfg(f, irmem);
        for (b = f->blocks; b; b = b->next) {
            if (b->npreds == 0 && b != f->blocks)
                continue;
            if (b->last->op == IR_JMP) {
                skip_empty(b);
                if (f->ssa)
                    skip_phis(b);
            } else if (f->ssa) {
                thread_jump(b);
            }
        }
        any = changed;
        if (changed)
            ir_cfg(f, irmem);
        changed = 0;
        for (b = f->blocks; b; b = b->next)
            while (join(b))
                ;
        if (changed)
            ir_cfg(f, irmem);
        if (any || changed) {
            opt_did |= DID_GRAPH;
            known = 0;
        }
    } while ((any || changed) && ++rounds < 8);
}

/* ---- loop rotation ---------------------------------------------------- */

/* Operands of the copied block are renamed through this table. */
static int *renamed;

static void rename_use(int *v, void *ctx)
{
    (void)ctx;
    if (renamed[*v] >= 0)
        *v = renamed[*v];
}

/* Small block without phis whose results nobody else reads? */
static int copyable(struct block *b, int limit)
{
    struct ins *i;
    int n = 0;

    for (i = b->first; i != b->last; i = i->next) {
        n += i->op == IR_CONST || i->op == IR_SLOT ? 0 : i->op == IR_CALL ? 6 : 1;
        if (n > limit || i->op == IR_PHI || i->op == IR_PARAM || i->op == IR_ALLOCA)
            return 0;
        if (i->dst >= 0)
            du.uses[i->dst] = 0;
    }
    /* count again, only the uses inside */
    for (i = b->first; i; i = i->next)
        ir_uses(i, count_use, &du);
    return 1;
}

/* while (c) body  becomes  if (c) do body while (c): the test at the top is copied
 * before the loop. Runs before mem2reg, where values seldom cross blocks. */
static int rotate(struct loop *l, const int *uses)
{
    struct block *h = l->header, *entry = NULL, *c;
    struct ins *i;
    int k, in_t, in_f, ok;

    if (h->last->op != IR_BR || l->nblocks < 2)
        return 0;
    in_t = in_loop(h->last->t, l);
    in_f = in_loop(h->last->f, l);
    if (in_t == in_f || (in_t ? h->last->t : h->last->f) == h)
        return 0;
    for (k = 0; k < h->npreds; k++) {
        struct block *p = h->preds[k];
        if (!in_loop(p, l)) {
            entry = p;
        } else if (p->last->op != IR_JMP) { /* does this latch leave the loop already? */
            int j, n = ir_nsuccs(p->last);
            for (j = 0; j < n; j++)
                if (!in_loop(ir_succ(p->last, j), l))
                    return 0;
        }
    }
    if (!entry)
        return 0;
    ok = copyable(h, 24);
    for (i = h->first; i != h->last && ok; i = i->next)
        if (i->dst >= 0 && du.uses[i->dst] != uses[i->dst])
            ok = 0;
    for (i = h->first; i; i = i->next)
        if (i->dst >= 0)
            du.uses[i->dst] = uses[i->dst];
    if (!ok)
        return 0;
    c = opt_block(fn, entry, l->depth - 1);
    c->loop = l->parent;
    for (i = h->first; i; i = i->next) {
        struct ins *n = ins_copy(i);
        ir_uses(n, rename_use, NULL);
        if (n->dst >= 0) {
            n->dst = new_vreg(fn, n->ty);
            renamed[i->dst] = n->dst;
        }
        ir_append(c, n);
    }
    for (k = 0; k < h->npreds; k++)
        if (!in_loop(h->preds[k], l))
            retarget(h->preds[k], h, c);
    return 1;
}

void pass_rotate(struct ir_func *f)
{
    struct loop *l;
    int k, n = f->nvregs, *uses;

    fn = f;
    cfg_analyse(f);
    if (!cfg.loops || cfg.irreducible)
        return;
    find_defs(f, &du);
    uses = NEWN(&tmpmem, int, n + 1);
    memcpy(uses, du.uses, (size_t)n * sizeof *uses);
    renamed = NEWN(&tmpmem, int, n + 1);
    for (k = 0; k < n; k++)
        renamed[k] = -1;
    for (l = cfg.loops; l; l = l->next)
        rotate(l, uses);
}
