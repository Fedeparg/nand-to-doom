/* Clean-up of the machine code when registers are known: moves of values that are
 * already there, blocks that only jump, returns reached by a jump, tail calls.
 * Instructions are only turned into others in place, removed ones into M_NOP. */
#include <string.h>
#include "mach.h"

static struct mfunc *m;

static int plain(int r)                 /* in a register and nowhere else */
{
    return r >= 0 && m->assign[r] >= 0 && m->copy[r] < 0;
}

/* Will emit.c print nothing for this instruction? */
static int silent(const struct mins *i)
{
    if (i->op == M_NOP || (i->rd >= FIRST_VREG && m->again[i->rd] >= 0))
        return 1;
    if (i->op != M_MV || i->rs1 < 0)
        return 0;
    if (m->assign[i->rd] < 0)
        return m->spill[i->rd] >= 0 && m->spill[i->rd] == m->spill[i->rs1];
    return m->assign[i->rd] == m->assign[i->rs1] && m->copy[i->rd] == m->copy[i->rs1];
}

/* ---- redundant moves -------------------------------------------------- */

static void forget(int *same, int *known, int r)
{
    int k;

    same[r] = -1;
    known[r] = 0;
    for (k = 0; k < 32; k++)
        if (same[k] == r)
            same[k] = -1;
}

static void redundant_moves(struct mblock *b)
{
    int same[32];                       /* register it was copied from, both unchanged since */
    int known[32];                      /* holds constant val[] */
    int32_t val[32];
    int i, k;

    for (k = 0; k < 32; k++) {
        same[k] = -1;
        known[k] = 0;
    }
    for (i = b->first; i < b->end; i++) {
        struct mins *c = &m->code[i];
        int rd;
        if (c->rd >= FIRST_VREG && m->again[c->rd] >= 0)
            continue;                   /* still needed where it is recomputed */
        if (silent(c)) {
            c->op = M_NOP;
            c->rd = c->rs1 = c->rs2 = -1;
            c->slot = -1;
            continue;
        }
        if (c->op == M_CALL) {
            for (k = 0; k < 32; k++) {
                same[k] = -1;
                known[k] = 0;
            }
            continue;
        }
        if (c->rd < 0 || m->assign[c->rd] < 0)
            continue;
        rd = m->assign[c->rd];
        if (c->op == M_MV && plain(c->rd) && c->rs1 >= 0 && m->assign[c->rs1] >= 0) {
            int rs = m->assign[c->rs1];
            if (same[rd] == rs || same[rs] == rd
                || (rs == R_ZERO ? known[rd] && val[rd] == 0 : known[rd] && known[rs] && val[rd] == val[rs])) {
                c->op = M_NOP;
                c->rd = c->rs1 = -1;
                continue;
            }
            forget(same, known, rd);
            if (rs == R_ZERO) {
                known[rd] = 1;
                val[rd] = 0;
            } else {
                same[rd] = same[rs] >= 0 ? same[rs] : rs;
                known[rd] = known[rs];
                val[rd] = val[rs];
            }
            continue;
        }
        if (c->op == M_LI) {
            if (plain(c->rd) && known[rd] && val[rd] == c->imm) {
                c->op = M_NOP;
                c->rd = -1;
                continue;
            }
            forget(same, known, rd);
            known[rd] = 1;
            val[rd] = c->imm;
            continue;
        }
        forget(same, known, rd);
    }
}

/* ---- jumps ------------------------------------------------------------ */

static struct mins *first_real(struct mblock *b)        /* or NULL */
{
    int i;

    for (i = b->first; i < b->end; i++)
        if (!silent(&m->code[i]))
            return &m->code[i];
    return NULL;
}

static int destination(int b)           /* where control really goes when it enters b */
{
    int n = 0;

    while (n++ < 20 && b < m->nblocks) {
        struct mins *i = first_real(&m->blocks[b]);
        if (!i && b + 1 < m->nblocks)
            b++;
        else if (i && i->op == M_J && i->target != b)
            b = i->target;
        else
            break;
    }
    return b;
}

static int falls_into(int b, int t)     /* is t the next block after b with code? */
{
    for (b++; b < t; b++)
        if (first_real(&m->blocks[b]))
            return 0;
    return b == t;
}

static int invert(int op)
{
    static const uint8_t inverse[] = {M_BNE, M_BEQ, M_BGE, M_BLT, M_BGEU, M_BLTU};

    return inverse[op - M_BEQ];
}

static struct mins *last_real(struct mblock *b, struct mins **before)
{
    int i;
    struct mins *last = NULL;

    *before = NULL;
    for (i = b->first; i < b->end; i++)
        if (!silent(&m->code[i])) {
            *before = last;
            last = &m->code[i];
        }
    return last;
}

/* b ends with a branch over a block that is just a jump: branch there instead, unless
 * something else still leads to that block or to an empty one in front of it (a branch
 * table, or a jump that could not be redirected: the block jumps to itself). */
static void branch_over_jump(int b, struct mins *c, const uint8_t *entered)
{
    struct mins *j, *p;
    int e = b + 1;

    while (e < m->nblocks && !first_real(&m->blocks[e]) && !entered[e])
        e++;
    if (e >= m->nblocks || entered[e])
        return;
    j = last_real(&m->blocks[e], &p);
    if (j && !p && j->op == M_J && falls_into(e, c->target)) {
        c->op = (uint8_t)invert(c->op);
        c->target = j->target;
        j->op = M_NOP;
    }
}

static void jumps(void)
{
    uint8_t *entered = NEWN(&bemem, uint8_t, m->nblocks + 1);  /* by a table or a jump */
    int b, i, k;

    for (b = 0; b < m->nblocks; b++)
        for (i = m->blocks[b].first; i < m->blocks[b].end; i++) {
            struct mins *c = &m->code[i];
            if (c->op >= M_BEQ && c->op <= M_J)
                c->target = destination(c->target);
            else if (c->op == M_JTAB)
                for (k = 0; k < c->u.sw->n; k++)
                    entered[c->u.sw->cases[k].blk->id] = 1;
        }
    for (i = 0; i < m->ncode; i++)              /* where they lead after redirecting */
        if (m->code[i].op >= M_BEQ && m->code[i].op <= M_J)
            entered[m->code[i].target] = 1;
    for (b = 0; b < m->nblocks; b++) {
        struct mins *p, *c = last_real(&m->blocks[b], &p);
        if (!c)
            continue;
        if (c->op == M_J && p && p->op >= M_BEQ && p->op <= M_BGEU && falls_into(b, p->target)) {
            p->op = (uint8_t)invert(p->op);     /* over the jump */
            p->target = c->target;
            c->op = M_NOP;
            c = p;
        }
        if (c->op >= M_BEQ && c->op <= M_BGEU)
            branch_over_jump(b, c, entered);
        if (c->op >= M_BEQ && c->op <= M_J && falls_into(b, c->target)) {
            c->op = M_NOP;
            continue;
        }
        if (c->op == M_J && m->cheap_return) {  /* to a return: return here */
            struct mins *r = first_real(&m->blocks[c->target]);
            if (r && r->op == M_RET)
                *c = *r;
        }
    }
}

/* Blocks nobody can get to any more. */
static void unreachable(void)
{
    uint8_t *seen = NEWN(&bemem, uint8_t, m->nblocks + 1);
    int *stack = NEWN(&bemem, int, m->nblocks + 1), sp = 0, b, i, k;

    seen[0] = 1;
    stack[sp++] = 0;
    while (sp > 0) {
        int falls = 1;
        b = stack[--sp];
        for (i = m->blocks[b].first; i < m->blocks[b].end; i++) {
            struct mins *c = &m->code[i];
            if (c->op >= M_BEQ && c->op <= M_J && !seen[c->target]) {
                seen[c->target] = 1;
                stack[sp++] = c->target;
            } else if (c->op == M_JTAB) {
                for (k = 0; k < c->u.sw->n; k++) {
                    int t = c->u.sw->cases[k].blk->id;
                    if (!seen[t]) {
                        seen[t] = 1;
                        stack[sp++] = t;
                    }
                }
            }
            if (c->op == M_J || c->op == M_JTAB || c->op == M_RET || c->op == M_TAIL || c->op == M_EBREAK) {
                falls = 0;
                break;
            }
        }
        if (falls && b + 1 < m->nblocks && !seen[b + 1]) {
            seen[b + 1] = 1;
            stack[sp++] = b + 1;
        }
    }
    for (b = 0; b < m->nblocks; b++)
        for (i = m->blocks[b].first; !seen[b] && i < m->blocks[b].end; i++) {
            struct mins *c = &m->code[i];
            if (c->rd >= FIRST_VREG && m->again[c->rd] >= 0)
                continue;
            c->op = M_NOP;
            c->rd = c->rs1 = c->rs2 = c->slot = c->target = -1;
        }
}

/* ---- tail calls ------------------------------------------------------- */

/* Is a caller-saved register kept in memory during this call? Then something is read
 * after it, like a result that is already where the return wants it. */
static int saved_around(int call)
{
    int k;

    for (k = 0; k < m->nsaves; k++)
        if (m->saves[k].call == call)
            return 1;
    return 0;
}

static void tail_calls(void)
{
    struct ir_func *f = m->ir;
    int b, i, others = 0, ok = !(f->variadic || f->has_alloca || f->calls_setjmp || m->out_size);

    for (i = 0; ok && i < m->ncode; i++)        /* somebody might have the address of a slot */
        if (m->code[i].op == M_ADDI && m->code[i].mode != A_IMM)
            ok = 0;
    for (b = 0; b < m->nblocks; b++) {
        struct mins *p, *c = last_real(&m->blocks[b], &p);
        if (ok && c && p && c->op == M_RET && p->op == M_CALL && !saved_around((int)(p - m->code))) {
            p->op = M_TAIL;
            c->op = M_NOP;
        }
    }
    for (i = 0; i < m->ncode; i++)
        others |= m->code[i].op == M_CALL;
    m->has_calls = others || m->uses_ra;
}

void postpass(struct mfunc *mf)
{
    int b, k, n = 0;

    m = mf;
    for (k = 0; k < 32; k++)
        n += m->used_saved >> k & 1;
    m->cheap_return = n <= 4;
    for (b = 0; b < m->nblocks; b++)
        redundant_moves(&m->blocks[b]);
    jumps();
    unreachable();
    jumps();
    tail_calls();
}
