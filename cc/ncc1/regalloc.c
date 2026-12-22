/* Linear-scan register allocation over whole live intervals.
 * Positions: instruction i reads its operands at 2i and writes its result at
 * 2i+1; intervals are half-open. Physical registers used explicitly (arguments,
 * results) have busy ranges; calls clobber every caller-saved register.
 * t5 and t6 are never allocated: they carry spilled values and far addresses. */
#include <stdlib.h>
#include <string.h>
#include "mach.h"

int opt_regs = 26;

struct interval {
    int reg;
    int start, end;
    uint32_t weight;            /* uses, scaled by loop depth */
};

struct range {
    int start, end;
};

struct ranges {                 /* ascending, disjoint */
    struct range *r;
    int n, cap;
};

static struct mfunc *m;
static struct ranges busy[32];
static struct ranges calls;     /* clobber points */

#define SAVED_MASK 0x0ffc0300u  /* s0-s11 */

/* Preference when no call is crossed: argument registers last so that hints
 * for them succeed more often, then callee-saved ones. */
static const uint8_t order[] = {
    15, 14, 13, 12, 11, 10, 5, 6, 7, 28, 29, 16, 17, 9, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 8
};

/* ---- busy ranges ------------------------------------------------------ */

static void add_range(struct ranges *s, int start, int end)
{
    if (s->n && s->r[s->n - 1].end >= start) {
        if (end > s->r[s->n - 1].end)
            s->r[s->n - 1].end = end;
        return;
    }
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 16;
        s->r = xrealloc(s->r, (size_t)s->cap * sizeof *s->r);
    }
    s->r[s->n].start = start;
    s->r[s->n++].end = end;
}

static int overlaps(const struct ranges *s, int start, int end)
{
    int lo = 0, hi = s->n;

    while (lo < hi) {                   /* first range ending after start */
        int mid = (lo + hi) / 2;
        if (s->r[mid].end <= start)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < s->n && s->r[lo].start < end;
}

static void phys_def(int r, int i)
{
    if (r != R_ZERO)
        add_range(&busy[r], 2 * i + 1, 2 * i + 2);
}

static void phys_use(int r, int i)
{
    struct ranges *s = &busy[r];

    if (r == R_ZERO)
        return;
    if (s->n == 0)                      /* live on entry */
        add_range(s, 0, 2 * i + 1);
    else if (s->r[s->n - 1].end < 2 * i + 1)
        s->r[s->n - 1].end = 2 * i + 1;
}

static void collect_ranges(void)
{
    int i, k;

    for (i = 0; i < 32; i++)
        busy[i].n = 0;
    calls.n = 0;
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
            add_range(&calls, 2 * i + 1, 2 * i + 2);
            phys_def(R_A0, i);          /* extended by the moves that follow, if any */
            phys_def(R_A0 + 1, i);
        } else if (n->op == M_RET) {
            for (k = 0; k < 2; k++)
                if (n->imm >> k & 1)
                    phys_use(R_A0 + k, i);
        }
        if (n->rd >= 0 && n->rd < FIRST_VREG)
            phys_def(n->rd, i);
    }
}

/* ---- live intervals --------------------------------------------------- */

static struct interval *iv;             /* by register number */

static void touch(int r, int pos_start, int pos_end)
{
    struct interval *v = &iv[r];

    if (v->end == 0 || pos_start < v->start)
        v->start = pos_start;
    if (pos_end > v->end)
        v->end = pos_end;
}

/* Registers that are live into some block, found from uses not preceded by a
 * definition in the block; the others need no data-flow analysis. */
static void live_across_blocks(void)
{
    int *index = NEWN(&bemem, int, m->nregs), *names;
    int *seen = NEWN(&bemem, int, m->nregs);    /* block + 1 of the last definition */
    int n = 0, b, i, k, changed, words;
    uint32_t *in, *out, *kill;

    for (b = 0; b < m->nblocks; b++)
        for (i = m->blocks[b].first; i < m->blocks[b].end; i++) {
            struct mins *c = &m->code[i];
            int u[2];
            u[0] = c->rs1;
            u[1] = c->rs2;
            for (k = 0; k < 2; k++)
                if (u[k] >= FIRST_VREG && seen[u[k]] != b + 1 && !index[u[k]])
                    index[u[k]] = ++n;
            if (c->rd >= FIRST_VREG)
                seen[c->rd] = b + 1;
        }
    if (n == 0)
        return;
    names = NEWN(&bemem, int, n);
    for (i = FIRST_VREG; i < m->nregs; i++)
        if (index[i])
            names[index[i] - 1] = i;
    words = (n + 31) / 32;
    in = NEWN(&bemem, uint32_t, m->nblocks * words);
    out = NEWN(&bemem, uint32_t, m->nblocks * words);
    kill = NEWN(&bemem, uint32_t, m->nblocks * words);
    for (b = 0; b < m->nblocks; b++) {
        uint32_t *gen = in + b * words, *kl = kill + b * words;
        for (i = m->blocks[b].first; i < m->blocks[b].end; i++) {
            struct mins *c = &m->code[i];
            int u[2];
            u[0] = c->rs1;
            u[1] = c->rs2;
            for (k = 0; k < 2; k++)
                if (u[k] >= FIRST_VREG && index[u[k]]) {
                    int x = index[u[k]] - 1;
                    if (!(kl[x / 32] >> (x % 32) & 1))
                        gen[x / 32] |= (uint32_t)1 << (x % 32);
                }
            if (c->rd >= FIRST_VREG && index[c->rd]) {
                int x = index[c->rd] - 1;
                kl[x / 32] |= (uint32_t)1 << (x % 32);
            }
        }
    }
    do {                                /* in starts as gen and only grows */
        changed = 0;
        for (b = m->nblocks - 1; b >= 0; b--) {
            struct mblock *mb = &m->blocks[b];
            uint32_t *o = out + b * words, *bi = in + b * words, *kl = kill + b * words;
            for (k = 0; k < mb->nsucc; k++) {
                uint32_t *si = in + mb->succ[k] * words;
                for (i = 0; i < words; i++)
                    o[i] |= si[i];
            }
            for (i = 0; i < words; i++) {
                uint32_t v = bi[i] | (o[i] & ~kl[i]);
                if (v != bi[i]) {
                    bi[i] = v;
                    changed = 1;
                }
            }
        }
    } while (changed);
    for (b = 0; b < m->nblocks; b++) {
        struct mblock *mb = &m->blocks[b];
        for (i = 0; i < n; i++) {
            if (in[b * words + i / 32] >> (i % 32) & 1)
                touch(names[i], 2 * mb->first, 2 * mb->first + 1);
            if (out[b * words + i / 32] >> (i % 32) & 1)
                touch(names[i], 2 * mb->end - 1, 2 * mb->end);
        }
    }
}

static void build_intervals(void)
{
    static const uint16_t scale[] = {1, 8, 64, 512, 4096};
    int b, i;

    for (b = 0; b < m->nblocks; b++) {
        int d = m->blocks[b].depth;
        uint32_t w = scale[d > 4 ? 4 : d];
        for (i = m->blocks[b].first; i < m->blocks[b].end; i++) {
            struct mins *c = &m->code[i];
            if (c->rs1 >= FIRST_VREG) {
                touch(c->rs1, 2 * i, 2 * i + 1);
                iv[c->rs1].weight += w;
            }
            if (c->rs2 >= FIRST_VREG) {
                touch(c->rs2, 2 * i, 2 * i + 1);
                iv[c->rs2].weight += w;
            }
            if (c->rd >= FIRST_VREG) {
                touch(c->rd, 2 * i + 1, 2 * i + 2);
                iv[c->rd].weight += w;
            }
        }
    }
    live_across_blocks();
}

/* ---- scan ------------------------------------------------------------- */

static int before(const struct interval *a, const struct interval *b)
{
    return a->start != b->start ? a->start < b->start : a->reg < b->reg;
}

static void sort_intervals(struct interval *v, int n)
{
    int start = n / 2, end = n, root, child;
    struct interval t;

    for (root = 1; root < n && !before(&v[root], &v[root - 1]); root++)
        ;
    if (root >= n)
        return;                         /* already sorted: the usual case */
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
            if (child + 1 < end && before(&v[child], &v[child + 1]))
                child++;
            if (!before(&v[root], &v[child]))
                break;
            t = v[root];
            v[root] = v[child];
            v[child] = t;
        }
    }
}

/* Is a cheaper to spill than b? Compares weight per unit of length. */
static int cheaper(const struct interval *a, const struct interval *b)
{
    uint64_t la = (uint64_t)(uint32_t)(a->end - a->start), lb = (uint64_t)(uint32_t)(b->end - b->start);
    uint64_t x = a->weight * lb, y = b->weight * la;

    return x != y ? x < y : a->end > b->end;
}

static void spill(int reg)
{
    m->assign[reg] = -1;
    m->spill[reg] = new_slot(m->ir, 4, 4, MT_I32);
}

void regalloc(struct mfunc *mf)
{
    struct interval *list, *occupant[32];
    int *hint, n = 0, i, k;
    int nregs = opt_regs < (int)sizeof order ? opt_regs : (int)sizeof order;

    m = mf;
    m->used_saved = 0;
    m->assign = NEWN(&bemem, int16_t, m->nregs);
    m->spill = NEWN(&bemem, int32_t, m->nregs);
    hint = NEWN(&bemem, int, m->nregs);
    iv = NEWN(&bemem, struct interval, m->nregs);
    for (i = 0; i < m->nregs; i++) {
        m->assign[i] = (int16_t)(i < FIRST_VREG ? i : -1);
        m->spill[i] = -1;
        iv[i].reg = i;
    }
    collect_ranges();
    build_intervals();
    for (i = 0; i < m->ncode; i++) {    /* moves suggest sharing a register */
        struct mins *c = &m->code[i];
        if (c->op == M_MV && c->rs1 != R_ZERO) {
            if (c->rd >= FIRST_VREG && !hint[c->rd])
                hint[c->rd] = c->rs1;
            if (c->rs1 >= FIRST_VREG && (!hint[c->rs1] || c->rd < FIRST_VREG))
                hint[c->rs1] = c->rd;
        }
    }
    list = NEWN(&bemem, struct interval, m->nregs);
    for (i = FIRST_VREG; i < m->nregs; i++)
        if (iv[i].end > 0)
            list[n++] = iv[i];
    sort_intervals(list, n);
    for (i = 0; i < 32; i++)
        occupant[i] = NULL;
    for (i = 0; i < n; i++) {
        struct interval *v = &list[i], *victim = NULL;
        int crosses = overlaps(&calls, v->start, v->end), best = -1, h = hint[v->reg];
        if (h >= FIRST_VREG)
            h = m->assign[h];
        for (k = -1; k < nregs; k++) {
            int r = k < 0 ? h : order[k];
            if (r <= 0 || r == R_SP || r == R_RA || (r == R_S0 && m->ir->has_alloca))
                continue;
            if (crosses && !(SAVED_MASK >> r & 1))
                continue;
            if (overlaps(&busy[r], v->start, v->end))
                continue;
            if (occupant[r] && occupant[r]->end > v->start) {
                if (!victim || cheaper(occupant[r], victim))
                    victim = occupant[r];
                continue;
            }
            /* prefer a callee-saved register that is already paid for */
            if (best < 0 || ((SAVED_MASK >> best & 1) && !(m->used_saved >> best & 1)
                             && (m->used_saved >> r & 1)))
                best = r;
            if (!(SAVED_MASK >> best & 1) || (m->used_saved >> best & 1))
                break;
        }
        if (best < 0) {
            if (!victim || !cheaper(victim, v)) {
                spill(v->reg);
                continue;
            }
            best = m->assign[victim->reg];
            spill(victim->reg);
        }
        m->assign[v->reg] = (int16_t)best;
        occupant[best] = v;
        if (SAVED_MASK >> best & 1)
            m->used_saved |= (uint32_t)1 << best;
    }
}
