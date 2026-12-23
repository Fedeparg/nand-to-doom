/* Register allocation by priority colouring over exact live ranges.
 * Positions: instruction i reads its operands at 2i and writes its result at 2i+1;
 * live ranges are lists of half-open segments, with holes. Steps:
 *  1. liveness, segments and definitions of every virtual register;
 *  2. coalescing: registers connected by a move share a class unless one is written
 *     while the other holds a different value that is still needed;
 *  3. classes take registers in order of spill cost per unit of length. What lives
 *     across calls gets a callee-saved register, or a caller-saved one that is saved
 *     around those calls, or lives in a stack slot, or is computed again at every use:
 *     whatever is cheapest.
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
static uint32_t *busy[32];      /* the same without what calls destroy */
static int *calls;              /* instruction numbers */
static uint32_t *call_freq;
static int ncalls;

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

static void set_bits(uint32_t *o, int start, int end)
{
    for (; start < end && (start & 31); start++)
        o[start >> 5] |= (uint32_t)1 << (start & 31);
    for (; start + 32 <= end; start += 32)
        o[start >> 5] = 0xffffffffu;
    for (; start < end; start++)
        o[start >> 5] |= (uint32_t)1 << (start & 31);
}

static void occupy(int r, int start, int end)
{
    set_bits(occupied[r], start, end);
    set_bits(busy[r], start, end);
}

static int is_occupied(const uint32_t *o, int start, int end)
{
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

static int fits(const uint32_t *o, const struct seg *s)
{
    for (; s; s = s->next)
        if (is_occupied(o, s->start, s->end))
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
        busy[i] = NEWN(&bemem, uint32_t, words);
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
                if (!(SAVED_MASK >> k & 1)) {
                    last_def[k] = 2 * i + 1;
                    set_bits(occupied[k], 2 * i + 1, 2 * i + 2);
                }
        } else if (n->op == M_RET) {
            for (k = 0; k < 2; k++)
                if (n->imm >> k & 1)
                    phys_use(R_A0 + k, i);
        }
        if (n->rd > 0 && n->rd < FIRST_VREG)
            phys_def(n->rd, i);
    }
}

static void find_calls(void)
{
    int b, i;

    ncalls = 0;
    for (i = 0; i < m->ncode; i++)
        ncalls += m->code[i].op == M_CALL;
    calls = NEWN(&bemem, int, ncalls + 1);
    call_freq = NEWN(&bemem, uint32_t, ncalls + 1);
    ncalls = 0;
    for (b = 0; b < m->nblocks; b++)
        for (i = m->blocks[b].first; i < m->blocks[b].end; i++)
            if (m->code[i].op == M_CALL) {
                calls[ncalls] = i;
                call_freq[ncalls++] = m->blocks[b].freq;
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

/* The register of the lowest bit in *set, which stands for names[*x] and up; clears it. */
static int next_name(uint32_t *set, int *x)
{
    int r;

    while (!(*set & 0xff)) {
        *set >>= 8;
        *x += 8;
    }
    while (!(*set & 1)) {
        *set >>= 1;
        ++*x;
    }
    r = names[*x];
    *set &= ~(uint32_t)1;
    return r;
}

static void build_ranges(void)
{
    int b, i, k, x, *live = NEWN(&bemem, int, m->nregs), nlive;

    open_end = NEWN(&bemem, int, m->nregs);
    for (b = m->nblocks - 1; b >= 0; b--) {
        struct mblock *mb = &m->blocks[b];
        uint32_t *o = live_out + b * words, *in = live_in + b * words;
        nlive = 0;
        for (k = 0; k < words; k++) {
            uint32_t set = o[k];
            for (x = 32 * k; set;)
                open_end[next_name(&set, &x)] = 2 * mb->end;
        }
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
        for (k = 0; k < words; k++) {
            uint32_t set = in[k];
            for (x = 32 * k; set;)
                live[nlive++] = next_name(&set, &x);
        }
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
        n += m->code[i].op == M_MV && !m->code[i].mode && m->code[i].rd >= FIRST_VREG && m->code[i].rs1 >= FIRST_VREG;
    v = NEWN(&bemem, struct move, n + 1);
    n = 0;
    for (b = 0; b < m->nblocks; b++)
        for (i = m->blocks[b].first; i < m->blocks[b].end; i++)
            if (m->code[i].op == M_MV && !m->code[i].mode && m->code[i].rd >= FIRST_VREG
                && m->code[i].rs1 >= FIRST_VREG) {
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

/* Calls that class c is live across: from *first on, how often they run in total. */
static uint32_t calls_crossed(int c, int *first)
{
    const struct seg *s;
    int lo = 0, hi = ncalls;
    uint32_t sum = 0;

    *first = -1;
    if (ncalls == 0)
        return 0;
    while (lo < hi) {                   /* first call after the start of the class */
        int mid = (lo + hi) / 2;
        if (2 * calls[mid] + 1 < rg[c].segs->start)
            lo = mid + 1;
        else
            hi = mid;
    }
    for (s = rg[c].segs; s && lo < ncalls; s = s->next) {
        while (lo < ncalls && 2 * calls[lo] + 1 < s->start)
            lo++;
        for (; lo < ncalls && 2 * calls[lo] + 1 < s->end; lo++) {
            if (*first < 0)
                *first = lo;
            sum += call_freq[lo];
        }
    }
    return sum;
}

static int capsaves;

static void save_around_calls(int c, int first, int slot, int store)
{
    const struct seg *s = rg[c].segs;
    int k;

    for (k = first; s && k < ncalls; k++) {
        while (s && s->end <= 2 * calls[k] + 1)
            s = s->next;
        if (!s || s->start > 2 * calls[k] + 1)
            continue;
        if (m->nsaves == capsaves) {
            struct call_save *v = NEWN(&bemem, struct call_save, capsaves * 2 + 64);
            if (m->nsaves)
                memcpy(v, m->saves, (size_t)m->nsaves * sizeof *v);
            m->saves = v;
            capsaves = capsaves * 2 + 64;
        }
        m->saves[m->nsaves].call = calls[k];
        m->saves[m->nsaves].reg = m->assign[c];
        m->saves[m->nsaves].slot = (int16_t)slot;
        m->saves[m->nsaves++].store = (uint8_t)store;
    }
}

static void colour(int c, int nregs)
{
    uint32_t gain[32], price, cost, in_memory, crossed, at_def = 0;
    struct hint *h;
    struct seg *s;
    struct def *d;
    int k, best = -1, volat = -1, again, first;

    memset(gain, 0, sizeof gain);
    for (h = hints[c]; h; h = h->next) {
        int r = h->other < FIRST_VREG ? h->other : m->assign[h->other];
        if (r > 0 && allowed(r))
            gain[r] += h->freq;
    }
    price = 0;                          /* of best */
    for (k = 0; k < nregs; k++) {
        int r = order[k];
        uint32_t p = (SAVED_MASK >> r & 1) && !(m->used_saved >> r & 1) ? 2 * ENTRY : 0;
        if (!allowed(r) || (best >= 0 && gain[r] + price <= gain[best] + p))
            continue;
        if (fits(occupied[r], rg[c].segs)) {
            best = r;
            price = p;
        }
    }
    again = recomputable(c);
    in_memory = rg[c].weight;
    if (again >= 0 && m->code[again].op != M_LA)
        in_memory -= in_memory / 4;
    if (best < 0 || price > 0) {
        /* a caller-saved register that is stored and loaded around calls? */
        crossed = calls_crossed(c, &first);
        for (d = rg[c].defs; d; d = d->next)
            at_def += m->blocks[d->block].freq;
        cost = crossed + (at_def < crossed ? at_def : crossed);
        if (first >= 0 && cost < in_memory && (best < 0 || cost < price)) {
            for (k = 0; k < nregs; k++) {
                int r = order[k];
                if (allowed(r) && !(SAVED_MASK >> r & 1) && (volat < 0 || gain[r] > gain[volat])
                    && fits(busy[r], rg[c].segs))
                    volat = r;
            }
        }
        if (volat >= 0) {
            int slot = new_slot(m->ir, 4, 4, MT_I32);
            m->assign[c] = (int16_t)volat;
            if (at_def < crossed)
                m->copy[c] = slot;
            save_around_calls(c, first, slot, at_def >= crossed);
            for (s = rg[c].segs; s; s = s->next)
                occupy(volat, s->start, s->end);
            return;
        }
        if (best >= 0 && in_memory <= price)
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

/* Order by call. */
static void sort_saves(void)
{
    struct call_save *v = NEWN(&bemem, struct call_save, m->nsaves + 1);
    int *start = NEWN(&bemem, int, m->ncode + 1), k, sum = 0;

    for (k = 0; k < m->nsaves; k++)
        start[m->saves[k].call]++;
    for (k = 0; k < m->ncode; k++) {
        int n = start[k];
        start[k] = sum;
        sum += n;
    }
    for (k = 0; k < m->nsaves; k++)
        v[start[m->saves[k].call]++] = m->saves[k];
    m->saves = v;
}

/* ---- live range splitting --------------------------------------------- */

/* What ends up in memory, or is computed at every use, gets a register of its own in
 * the loops that only read it: a new virtual register is set before the loop. Then
 * everything is allocated again. */

struct split {
    struct split *next;
    int from, to;               /* registers */
    int loop;                   /* header */
    struct mins *how;           /* to compute 'from' again instead of copying it, or NULL */
};
static struct split **splits;   /* by register split */
static struct split **at_entry; /* by block */
static int *made_for;           /* registers made here: header of their loop, else -1 */

static int in_loop(int b, int h)
{
    if (b == h)
        return 1;
    for (b = m->blocks[b].head; b >= 0; b = m->blocks[b].head)
        if (b == h)
            return 1;
    return 0;
}

static int loop_for(int r, int b)       /* where to split r for a use in block b, or -1 */
{
    int c = find(r), h = m->blocks[b].is_head ? b : m->blocks[b].head, best = -1;
    struct def *d;

    for (; h >= 0; h = m->blocks[h].head) {
        if (h == made_for[r])
            break;
        for (d = rg[c].defs; d && !in_loop(d->block, h); d = d->next)
            ;
        if (d)
            break;
        if (m->blocks[h].entry >= 0 && m->blocks[m->blocks[h].entry].freq < m->blocks[b].freq)
            best = h;
    }
    return best;
}

static int split_use(int r, int b)
{
    struct split *s;
    int h;

    if (r < FIRST_VREG || m->assign[r] >= 0 || (m->spill[r] < 0 && m->again[r] < 0) || (h = loop_for(r, b)) < 0)
        return r;
    for (s = splits[r]; s; s = s->next)
        if (s->loop == h)
            return s->to;
    s = NEW(&bemem, struct split);
    s->from = r;
    s->to = m->nregs++;
    s->loop = h;
    if (m->again[r] >= 0) {
        s->how = NEW(&bemem, struct mins);
        *s->how = m->code[m->again[r]];
    }
    s->next = splits[r];
    splits[r] = s;
    return s->to;
}

static int split_ranges(void)
{
    int b, i, k, n = m->nregs, extra, end;
    int *old = made_for;
    struct split *s;

    splits = NEWN(&bemem, struct split *, n);
    for (b = 0; b < m->nblocks; b++)
        for (i = m->blocks[b].first; i < m->blocks[b].end; i++) {
            struct mins *c = &m->code[i];
            c->rs1 = split_use(c->rs1, b);
            c->rs2 = split_use(c->rs2, b);
        }
    extra = m->nregs - n;
    if (extra == 0)
        return 0;
    made_for = NEWN(&bemem, int, m->nregs);
    at_entry = NEWN(&bemem, struct split *, m->nblocks);
    memcpy(made_for, old, (size_t)n * sizeof *old);
    for (k = 0; k < n; k++)
        for (s = splits[k]; s; s = s->next) {
            struct split *t = NEW(&bemem, struct split);
            int e = m->blocks[s->loop].entry;
            made_for[s->to] = s->loop;
            *t = *s;
            t->next = at_entry[e];
            at_entry[e] = t;
        }
    if (m->ncode + extra > m->capcode) {
        m->capcode = (m->ncode + extra) * 2;
        m->code = xrealloc(m->code, (size_t)m->capcode * sizeof *m->code);
    }
    end = m->ncode + extra;
    m->ncode = end;
    for (b = m->nblocks - 1; b >= 0; b--) {     /* backwards, in place */
        struct mblock *mb = &m->blocks[b];
        i = mb->end - 1;
        mb->end = end;
        if (at_entry[b] && i >= mb->first && m->code[i].op == M_J)
            m->code[--end] = m->code[i--];
        for (s = at_entry[b]; s; s = s->next) {
            struct mins *c = &m->code[--end];
            if (s->how) {
                *c = *s->how;
                c->rd = s->to;
                continue;
            }
            memset(c, 0, sizeof *c);
            c->op = M_MV;
            c->mode = 1;                        /* not to be coalesced */
            c->rd = s->to;
            c->rs1 = s->from;
            c->rs2 = c->slot = c->target = -1;
        }
        for (; i >= mb->first; i--)
            m->code[--end] = m->code[i];
        mb->first = end;
    }
    return 1;
}

static void allocate(void);

void regalloc(struct mfunc *mf)
{
    int i, rounds = opt_level >= 2 ? 4 : 1, nslots = mf->ir->nslots;

    m = mf;
    made_for = NEWN(&bemem, int, m->nregs);
    for (i = 0; i < m->nregs; i++)
        made_for[i] = -1;
    for (;;) {
        m->ir->nslots = nslots;
        allocate();
        if (--rounds == 0 || !split_ranges())
            break;
    }
}

/* Results nobody reads: splitting leaves some behind. */
static void remove_unused(void)
{
    int *uses = NEWN(&bemem, int, m->nregs), i;

    for (i = 0; i < m->ncode; i++) {
        if (m->code[i].rs1 >= 0)
            uses[m->code[i].rs1]++;
        if (m->code[i].rs2 >= 0)
            uses[m->code[i].rs2]++;
    }
    for (i = m->ncode - 1; i >= 0; i--) {
        struct mins *c = &m->code[i];
        if (c->rd < FIRST_VREG || uses[c->rd] || !(c->op < M_LB || (c->op >= M_LI && c->op <= M_MV)))
            continue;
        if (c->rs1 >= 0)
            uses[c->rs1]--;
        if (c->rs2 >= 0)
            uses[c->rs2]--;
        c->op = M_NOP;
        c->rd = c->rs1 = c->rs2 = c->slot = -1;
    }
}

static void allocate(void)
{
    int *list, n = 0, i;
    int nregs = opt_regs < (int)sizeof order ? opt_regs : (int)sizeof order;

    remove_unused();
    m->used_saved = 0;
    m->assign = NEWN(&bemem, int16_t, m->nregs);
    m->spill = NEWN(&bemem, int32_t, m->nregs);
    m->again = NEWN(&bemem, int32_t, m->nregs);
    m->copy = NEWN(&bemem, int32_t, m->nregs);
    m->saves = NULL;
    m->nsaves = capsaves = 0;
    parent = NEWN(&bemem, int, m->nregs);
    rg = NEWN(&bemem, struct range, m->nregs);
    for (i = 0; i < m->nregs; i++) {
        m->assign[i] = (int16_t)(i < FIRST_VREG ? i : -1);
        m->spill[i] = m->again[i] = m->copy[i] = -1;
        parent[i] = i;
    }
    find_occupied();
    find_calls();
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
        m->copy[i] = m->copy[c];
    }
    if (m->nsaves)
        sort_saves();
}
