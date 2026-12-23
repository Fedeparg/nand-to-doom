/* Register allocation by priority colouring over exact live ranges.
 * Positions: instruction i reads its operands at 2i and writes its result at 2i+1;
 * live ranges are lists of half-open segments, with holes. Steps:
 *  1. liveness, segments and definitions of every virtual register;
 *  2. coalescing: registers connected by a move share a class unless one is written
 *     while the other holds a different value that is still needed;
 *  3. classes take registers in order of spill cost per unit of length. What does not
 *     fit, or is not worth saving a callee-saved register, lives in a stack slot or
 *     is computed again at every use.
 * Physical registers used explicitly (arguments, results) are busy in the ranges where
 * they are; calls write every caller-saved register.
 * t5 and t6 are never allocated: they carry spilled values and far addresses. */
#include <stdlib.h>
#include <string.h>
#include "mach.h"

int opt_regs = 26;

struct seg {
    struct seg *next;
    int start, end;
};

struct def {
    struct def *next;
    int pos;                    /* 2i+1 */
    int from;                   /* source register if the instruction is a move, else -1 */
    int block;
};

struct range {                  /* one per virtual register; the class leader's counts */
    struct seg *segs;           /* ascending, disjoint */
    struct def *defs;           /* ascending */
    uint32_t weight;            /* executions of its uses and definitions */
    int size;
};

static struct mfunc *m;
static struct range *rg;
static int *parent;             /* union-find */
static uint32_t *occupied[32];  /* bitmap of positions */

#define SAVED_MASK 0x0ffc0300u  /* s0-s11 */
#define ENTRY 256               /* frequency of the entry block */

/* Preference when no call is crossed: argument registers last so that hints
 * for them succeed more often, then callee-saved ones. */
static const uint8_t order[] = {
    15, 14, 13, 12, 11, 10, 5, 6, 7, 28, 29, 16, 17, 9, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 8
};

static int find(int r)
{
    while (parent[r] != r) {
        parent[r] = parent[parent[r]];
        r = parent[r];
    }
    return r;
}

/* ---- occupied positions of physical registers -------------------------- */

static void occupy(int r, int start, int end)
{
    uint32_t *o = occupied[r];

    for (; start < end && (start & 31); start++)
        o[start >> 5] |= (uint32_t)1 << (start & 31);
    for (; start + 32 <= end; start += 32)
        o[start >> 5] = 0xffffffffu;
    for (; start < end; start++)
        o[start >> 5] |= (uint32_t)1 << (start & 31);
}

static int is_occupied(int r, int start, int end)
{
    const uint32_t *o = occupied[r];
    int first = start >> 5, last = (end - 1) >> 5, k;
    uint32_t head = 0xffffffffu << (start & 31), tail = 0xffffffffu >> (31 - ((end - 1) & 31));

    if (first == last)
        return (o[first] & head & tail) != 0;
    if ((o[first] & head) || (o[last] & tail))
        return 1;
    for (k = first + 1; k < last; k++)
        if (o[k])
            return 1;
    return 0;
}

static int fits(int r, const struct seg *s)
{
    for (; s; s = s->next)
        if (is_occupied(r, s->start, s->end))
            return 0;
    return 1;
}

static int last_def[32];

static void phys_use(int r, int i)
{
    if (r != R_ZERO)
        occupy(r, last_def[r], 2 * i + 1);
}

static void phys_def(int r, int i)
{
    last_def[r] = 2 * i + 1;
    occupy(r, 2 * i + 1, 2 * i + 2);
}

static void find_occupied(void)
{
    int i, k, words = (2 * m->ncode + 31) / 32 + 1;

    for (i = 0; i < 32; i++) {
        occupied[i] = NEWN(&bemem, uint32_t, words);
        last_def[i] = 0;                /* live on entry */
    }
    for (i = 0; i < m->ncode; i++) {
        struct mins *n = &m->code[i];
        if (n->rs1 >= 0 && n->rs1 < FIRST_VREG)
            phys_use(n->rs1, i);
        if (n->rs2 >= 0 && n->rs2 < FIRST_VREG)
            phys_use(n->rs2, i);
        if (n->op == M_CALL) {
            for (k = 0; k < 8; k++)
                if (n->imm >> k & 1)
                    phys_use(R_A0 + k, i);
            for (k = 5; k < 32; k++)
                if (!(SAVED_MASK >> k & 1))
                    phys_def(k, i);
        } else if (n->op == M_RET) {
            for (k = 0; k < 2; k++)
                if (n->imm >> k & 1)
                    phys_use(R_A0 + k, i);
        }
        if (n->rd > 0 && n->rd < FIRST_VREG)
            phys_def(n->rd, i);
    }
}

/* ---- liveness --------------------------------------------------------- */

static int *names, nnames;      /* registers live into some block, and their numbers + 1 */
static int *index_of;
static uint32_t *live_in, *live_out;
static int words;

/* Registers read in some block before being written there; all others are local. */
static void find_global(void)
{
    int *seen = NEWN(&bemem, int, m->nregs);    /* block + 1 of the last definition */
    int b, i, k;

    index_of = NEWN(&bemem, int, m->nregs);
    nnames = 0;
    for (b = 0; b < m->nblocks; b++)
        for (i = m->blocks[b].first; i < m->blocks[b].end; i++) {
            struct mins *c = &m->code[i];
            for (k = 0; k < 2; k++) {
                int r = k ? c->rs2 : c->rs1;
                if (r >= FIRST_VREG && seen[r] != b + 1 && !index_of[r])
                    index_of[r] = ++nnames;
            }
            if (c->rd >= FIRST_VREG)
                seen[c->rd] = b + 1;
        }
    names = NEWN(&bemem, int, nnames + 1);
    for (i = FIRST_VREG; i < m->nregs; i++)
        if (index_of[i])
            names[index_of[i] - 1] = i;
}

static void find_liveness(void)
{
    int b, i, k, changed;
    uint32_t *kill;

    words = (nnames + 31) / 32;
    live_in = NEWN(&bemem, uint32_t, m->nblocks * words + 1);
    live_out = NEWN(&bemem, uint32_t, m->nblocks * words + 1);
    kill = NEWN(&bemem, uint32_t, m->nblocks * words + 1);
    for (b = 0; b < m->nblocks; b++) {
        uint32_t *gen = live_in + b * words, *kl = kill + b * words;
        for (i = m->blocks[b].first; i < m->blocks[b].end; i++) {
            struct mins *c = &m->code[i];
            for (k = 0; k < 2; k++) {
                int r = k ? c->rs2 : c->rs1;
                if (r >= FIRST_VREG && index_of[r]) {
                    int x = index_of[r] - 1;
                    if (!(kl[x / 32] >> (x % 32) & 1))
                        gen[x / 32] |= (uint32_t)1 << (x % 32);
                }
            }
            if (c->rd >= FIRST_VREG && index_of[c->rd]) {
                int x = index_of[c->rd] - 1;
                kl[x / 32] |= (uint32_t)1 << (x % 32);
            }
        }
    }
    do {                                /* in starts as gen and only grows */
        changed = 0;
        for (b = m->nblocks - 1; b >= 0; b--) {
            struct mblock *mb = &m->blocks[b];
            uint32_t *o = live_out + b * words, *in = live_in + b * words, *kl = kill + b * words;
            for (k = 0; k < mb->nsucc; k++) {
                uint32_t *s = live_in + mb->succ[k] * words;
                for (i = 0; i < words; i++)
                    o[i] |= s[i];
            }
            for (i = 0; i < words; i++) {
                uint32_t v = in[i] | (o[i] & ~kl[i]);
                if (v != in[i]) {
                    in[i] = v;
                    changed = 1;
                }
            }
        }
    } while (changed);
}

/* ---- segments --------------------------------------------------------- */

static int *open_end;                   /* end of the segment being built backwards, or 0 */

static void add_segment(int r, int start, int end)
{
    struct range *v = &rg[r];

    v->size += end - start;
    if (v->segs && v->segs->start == end) {
        v->segs->start = start;
    } else {
        struct seg *s = NEW(&bemem, struct seg);
        s->start = start;
        s->end = end;
        s->next = v->segs;
        v->segs = s;
    }
}

static void add_def(int r, int i, int b)
{
    struct def *d = NEW(&bemem, struct def);

    d->pos = 2 * i + 1;
    d->from = m->code[i].op == M_MV && m->code[i].rs1 >= FIRST_VREG ? m->code[i].rs1 : -1;
    d->block = b;
    d->next = rg[r].defs;
    rg[r].defs = d;
}

static void build_ranges(void)
{
    int b, i, k, x, *live = NEWN(&bemem, int, m->nregs), nlive;

    open_end = NEWN(&bemem, int, m->nregs);
    for (b = m->nblocks - 1; b >= 0; b--) {
        struct mblock *mb = &m->blocks[b];
        uint32_t *o = live_out + b * words, *in = live_in + b * words;
        nlive = 0;
        for (k = 0; k < words; k++)
            if (o[k])
                for (x = 32 * k; x < 32 * k + 32 && x < nnames; x++)
                    if (o[k] >> (x % 32) & 1)
                        open_end[names[x]] = 2 * mb->end;
        for (i = mb->end - 1; i >= mb->first; i--) {
            struct mins *c = &m->code[i];
            if (c->rd >= FIRST_VREG) {
                int end = open_end[c->rd];
                add_segment(c->rd, 2 * i + 1, end ? end : 2 * i + 2);
                add_def(c->rd, i, b);
                open_end[c->rd] = 0;
                rg[c->rd].weight += mb->freq;
            }
            for (k = 0; k < 2; k++) {
                int r = k ? c->rs2 : c->rs1;
                if (r < FIRST_VREG)
                    continue;
                rg[r].weight += mb->freq;
                if (!open_end[r])
                    open_end[r] = 2 * i + 1;
            }
        }
        for (k = 0; k < words; k++)
            if (in[k])
                for (x = 32 * k; x < 32 * k + 32 && x < nnames; x++)
                    if (in[k] >> (x % 32) & 1)
                        live[nlive++] = names[x];
        for (k = 0; k < nlive; k++) {
            add_segment(live[k], 2 * mb->first, open_end[live[k]]);
            open_end[live[k]] = 0;
        }
    }
}

/* ---- coalescing ------------------------------------------------------- */

/* Do the instructions of definitions e and d, in this order, write the same constant or
 * copy the same unchanged register? */
static int same_effect(const struct def *e, const struct def *d)
{
    const struct mins *x = &m->code[e->pos >> 1], *y = &m->code[d->pos >> 1];
    const struct def *k;

    if (e->block != d->block || x->op != y->op || (x->op != M_LI && x->op != M_MV) || x->rs1 != y->rs1
        || x->imm != y->imm)
        return 0;
    if (x->rs1 > 0 && x->rs1 < FIRST_VREG)
        return 0;
    if (x->rs1 >= FIRST_VREG)
        for (k = rg[find(x->rs1)].defs; k && k->pos < d->pos; k = k->next)
            if (k->pos > e->pos)
                return 0;
    return 1;
}

/* Is some definition of a in a live segment of b, other than one that writes the value b
 * has at that point anyway? */
static int written_while_live(int a, int b)
{
    const struct def *d, *e = rg[b].defs, *last = NULL;
    const struct seg *s = rg[b].segs;

    for (d = rg[a].defs; d; d = d->next) {
        while (s && s->end <= d->pos)
            s = s->next;
        if (!s)
            return 0;
        if (s->start > d->pos || (d->from >= 0 && find(d->from) == b))
            continue;
        for (; e && e->pos < d->pos; e = e->next)
            last = e;
        if (!last || !same_effect(last, d))
            return 1;
    }
    return 0;
}

static void merge_classes(int a, int b)         /* b joins a */
{
    struct seg *x = rg[a].segs, *y = rg[b].segs, *t, **sp = &rg[a].segs, *last = NULL;
    struct def *d = rg[a].defs, *e = rg[b].defs, **dp = &rg[a].defs;

    parent[b] = a;
    rg[a].weight += rg[b].weight;
    rg[a].size = 0;
    while (x || y) {
        if (!y || (x && x->start <= y->start)) {
            t = x;
            x = x->next;
        } else {
            t = y;
            y = y->next;
        }
        if (last && t->start <= last->end) {
            if (t->end > last->end) {
                rg[a].size += t->end - last->end;
                last->end = t->end;
            }
            continue;
        }
        rg[a].size += t->end - t->start;
        *sp = last = t;
        sp = &t->next;
    }
    *sp = NULL;
    while (d || e) {
        struct def *n;
        if (!e || (d && d->pos < e->pos)) {
            n = d;
            d = d->next;
        } else {
            n = e;
            e = e->next;
        }
        *dp = n;
        dp = &n->next;
    }
    *dp = NULL;
}

struct move {
    int i;
    uint32_t freq;
};

static int hotter(const struct move *a, const struct move *b)
{
    return a->freq != b->freq ? a->freq > b->freq : a->i < b->i;
}

static void sort_moves(struct move *v, int n)
{
    int start = n / 2, end = n, root, child;
    struct move t;

    while (end > 1) {
        if (start > 0) {
            start--;
        } else {
            end--;
            t = v[end];
            v[end] = v[0];
            v[0] = t;
        }
        for (root = start; (child = 2 * root + 1) < end; root = child) {
            if (child + 1 < end && hotter(&v[child], &v[child + 1]))
                child++;
            if (!hotter(&v[root], &v[child]))
                break;
            t = v[root];
            v[root] = v[child];
            v[child] = t;
        }
    }
}

static void coalesce(void)
{
    struct move *v;
    int b, i, n = 0;

    for (i = 0; i < m->ncode; i++)
        n += m->code[i].op == M_MV && m->code[i].rd >= FIRST_VREG && m->code[i].rs1 >= FIRST_VREG;
    v = NEWN(&bemem, struct move, n + 1);
    n = 0;
    for (b = 0; b < m->nblocks; b++)
        for (i = m->blocks[b].first; i < m->blocks[b].end; i++)
            if (m->code[i].op == M_MV && m->code[i].rd >= FIRST_VREG && m->code[i].rs1 >= FIRST_VREG) {
                v[n].i = i;
                v[n++].freq = m->blocks[b].freq;
            }
    sort_moves(v, n);
    for (i = 0; i < n; i++) {
        struct mins *c = &m->code[v[i].i];
        int x = find(c->rd), y = find(c->rs1);
        if (x != y) {
            if (written_while_live(x, y) || written_while_live(y, x))
                continue;
            if (x < y)
                merge_classes(x, y);
            else
                merge_classes(y, x);
            x = find(x);
        }
        /* the move costs nothing now */
        rg[x].weight -= 2 * v[i].freq;
    }
}

/* ---- colouring -------------------------------------------------------- */

/* Should class a choose before class b? The one that costs more per unit of length. */
static int before(int a, int b)
{
    uint64_t x = (uint64_t)rg[a].weight * (uint32_t)rg[b].size;
    uint64_t y = (uint64_t)rg[b].weight * (uint32_t)rg[a].size;

    return x != y ? x > y : a < b;
}

static void sort_classes(int *v, int n)
{
    int start = n / 2, end = n, root, child, t;

    while (end > 1) {
        if (start > 0) {
            start--;
        } else {
            end--;
            t = v[end];
            v[end] = v[0];
            v[0] = t;
        }
        for (root = start; (child = 2 * root + 1) < end; root = child) {
            if (child + 1 < end && before(v[child], v[child + 1]))
                child++;
            if (!before(v[root], v[child]))
                break;
            t = v[root];
            v[root] = v[child];
            v[child] = t;
        }
    }
}

/* Moves between a class and something else make sharing its register worthwhile. */
struct hint {
    struct hint *next;
    int other;                  /* physical register or register of another class */
    uint32_t freq;
};
static struct hint **hints;

static void add_hint(int r, int other, uint32_t freq)
{
    struct hint *h = NEW(&bemem, struct hint);

    h->other = other;
    h->freq = freq;
    h->next = hints[r];
    hints[r] = h;
}

static void find_hints(void)
{
    int b, i;

    hints = NEWN(&bemem, struct hint *, m->nregs);
    for (b = 0; b < m->nblocks; b++)
        for (i = m->blocks[b].first; i < m->blocks[b].end; i++) {
            struct mins *c = &m->code[i];
            int x, y;
            if (c->op != M_MV || c->rs1 == R_ZERO)
                continue;
            x = find(c->rd);
            y = find(c->rs1);
            if (x == y)
                continue;
            if (x >= FIRST_VREG)
                add_hint(x, y, m->blocks[b].freq);
            if (y >= FIRST_VREG)
                add_hint(y, x, m->blocks[b].freq);
        }
}

static int allowed(int r)
{
    return r > R_TP && r < R_T5 && !(r == R_S0 && m->ir->has_alloca);
}

/* The class only holds a constant or an address: the instruction that computes it. */
static int recomputable(int c)
{
    const struct mins *i;

    if (!rg[c].defs || rg[c].defs->next)
        return -1;
    i = &m->code[rg[c].defs->pos >> 1];
    if (i->op == M_LI || i->op == M_LUI || i->op == M_LA || (i->op == M_ADDI && i->mode == A_SLOT)
        || (i->op == M_MV && i->rs1 == R_ZERO))
        return rg[c].defs->pos >> 1;
    return -1;
}

static void colour(int c, int nregs)
{
    uint32_t gain[32], cost;
    struct hint *h;
    struct seg *s;
    int k, best = -1, again;

    memset(gain, 0, sizeof gain);
    for (h = hints[c]; h; h = h->next) {
        int r = h->other < FIRST_VREG ? h->other : m->assign[h->other];
        if (r > 0 && allowed(r))
            gain[r] += h->freq;
    }
    for (k = 0; k < nregs; k++) {
        int r = order[k];
        if (!allowed(r) || (best >= 0 && gain[r] <= gain[best]))
            continue;
        if (fits(r, rg[c].segs))
            best = r;
    }
    again = recomputable(c);
    if (best >= 0 && (SAVED_MASK >> best & 1) && !(m->used_saved >> best & 1)) {
        /* another callee-saved register: one that is saved already, or is it worth it? */
        for (k = 0; k < nregs; k++)
            if (allowed(order[k]) && (m->used_saved >> order[k] & 1) && fits(order[k], rg[c].segs)) {
                best = order[k];
                break;
            }
        cost = rg[c].weight;
        if (again >= 0)
            cost -= m->code[again].op == M_LA ? 0 : cost / 4;
        if (!(m->used_saved >> best & 1) && cost <= 2 * ENTRY)
            best = -1;
    }
    if (best < 0) {
        if (again >= 0)
            m->again[c] = again;
        else
            m->spill[c] = new_slot(m->ir, 4, 4, MT_I32);
        return;
    }
    m->assign[c] = (int16_t)best;
    if (SAVED_MASK >> best & 1)
        m->used_saved |= (uint32_t)1 << best;
    for (s = rg[c].segs; s; s = s->next)
        occupy(best, s->start, s->end);
}

void regalloc(struct mfunc *mf)
{
    int *list, n = 0, i;
    int nregs = opt_regs < (int)sizeof order ? opt_regs : (int)sizeof order;

    m = mf;
    m->used_saved = 0;
    m->assign = NEWN(&bemem, int16_t, m->nregs);
    m->spill = NEWN(&bemem, int32_t, m->nregs);
    m->again = NEWN(&bemem, int32_t, m->nregs);
    parent = NEWN(&bemem, int, m->nregs);
    rg = NEWN(&bemem, struct range, m->nregs);
    for (i = 0; i < m->nregs; i++) {
        m->assign[i] = (int16_t)(i < FIRST_VREG ? i : -1);
        m->spill[i] = m->again[i] = -1;
        parent[i] = i;
    }
    find_occupied();
    find_global();
    find_liveness();
    build_ranges();
    coalesce();
    find_hints();
    list = NEWN(&bemem, int, m->nregs);
    for (i = FIRST_VREG; i < m->nregs; i++)
        if (parent[i] == i && rg[i].segs)
            list[n++] = i;
    sort_classes(list, n);
    for (i = 0; i < n; i++)
        colour(list[i], nregs);
    for (i = FIRST_VREG; i < m->nregs; i++) {
        int c = find(i);
        m->assign[i] = m->assign[c];
        m->spill[i] = m->spill[c];
        m->again[i] = m->again[c];
    }
}
