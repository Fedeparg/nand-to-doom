/* Inlining of calls to functions of the same file. Callees are optimised first (see
 * optimize_unit), so what is copied is SSA code that is already clean. */
#include <stdlib.h>
#include <string.h>
#include "opt.h"

#define TINY 6                  /* always worth it: a call costs as much */
#define SMALL 24                /* where it runs as often as the caller */
#define MEDIUM 60               /* in loops */
#define SPREAD 200              /* what all copies together may take, beyond the limits above */
#define ONCE 400                /* the only call of a static function */
#define CALLER_MAX 5000

/* Instructions that will exist in the machine code, roughly; -1: cannot be inlined. */
static int body_size(struct symbol *s)
{
    struct ir_func *f = s->fn;
    struct block *b;
    struct ins *i;
    int k, n = 0;

    if (!f || !f->ssa || f->variadic || f->has_alloca || f->calls_setjmp || s->is_weak || s->alias
        || s->noinline)
        return -1;
    for (k = 0; k < f->nslots; k++)
        if (f->slots[k].is_incoming || f->slots[k].is_volatile)
            return -1;
    for (b = f->blocks; b; b = b->next)
        for (i = b->first; i; i = i->next)
            switch (i->op) {
            case IR_VASTART: case IR_ALLOCA: case IR_STACKSAVE: case IR_STACKRESTORE: case IR_FRAMEADDR:
                return -1;
            case IR_CONST: case IR_SYM: case IR_SLOT: case IR_PARAM: case IR_PHI: case IR_COPY: case IR_NOP:
            case IR_JMP: case IR_RET:
                break;
            case IR_CALL:
                n += 3 + i->x.call->nargs;
                break;
            case IR_SWITCH:
                n += 6;
                break;
            case IR_MEMCPY: case IR_MEMZERO:
                n += 6;
                break;
            case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV:
                n += 4;
                break;
            default:
                n += i->ty == IT_I64 || i->ty == IT_F64 || i->aty == IT_I64 ? 3 : 1;
            }
    return n;
}

static int matches(struct ins *call, struct ir_func *g)
{
    struct ir_call *c = call->x.call;
    struct block *b;
    int k;

    if (c->nargs != g->nparams)
        return 0;
    for (k = 0; k < c->nargs; k++)
        if (c->types[k] != g->ptypes[k])
            return 0;
    if (call->dst < 0)
        return 1;
    for (b = g->blocks; b; b = b->next)
        if (b->last->op == IR_RET && b->last->a >= 0 && g->vtypes[b->last->a] != call->ty)
            return 0;
    return 1;
}

static int wanted(struct ir_func *f, struct block *b, struct ins *call, int size)
{
    struct symbol *s = call->sym;
    struct ir_call *c = call->x.call;
    int limit = SMALL, few = size * s->ncalls <= SPREAD;

    if (b->last->op == IR_TRAP)
        return 0;                       /* does not return: not worth any space */
    if (s->linkage != LK_EXTERN && s->ncalls == 1 && !s->address_taken)
        limit = b->freq >= 256 ? ONCE : MEDIUM;     /* rare paths should not cost registers */
    else if (b->freq < 256 && !few)
        limit = TINY;
    else if (b->depth > 0 && few)
        limit = MEDIUM;
    if (limit <= SMALL)
        limit += 2 * c->nargs;
    return size <= limit && f->nvregs < CALLER_MAX * 4;
}

/* ---- copying ---------------------------------------------------------- */

static int *map;                        /* vreg of the callee -> vreg here */
static struct block **blocks;           /* block of the callee, by id -> copy */

static void rename_vreg(int *v, void *ctx)
{
    (void)ctx;
    *v = map[*v];
}

static int zero(struct ir_func *f, struct block *b, struct ins *pos, int ty)
{
    struct ins *i = new_ins(irmem, IR_CONST);

    i->ty = (uint8_t)ty;
    i->dst = new_vreg(f, ty);
    i->loc = pos->loc;
    ir_insert_before(b, pos, i);
    return i->dst;
}

/* Replace the call in b by the body of its function; returns the block with what
 * followed the call. */
static struct block *expand(struct ir_func *f, struct block *b, struct ins *call)
{
    struct ir_func *g = call->sym->fn;
    struct block *rest = opt_block(f, b, b->depth), *at = b, *p;
    struct ins *i, *n, *result = NULL, *j;
    int k, v, slot0 = f->nslots, nblocks = 0;

    rest->freq = b->freq;
    while (call->next) {                /* the tail moves to 'rest' */
        i = call->next;
        ir_remove(b, i);
        ir_append(rest, i);
    }
    for (k = ir_nsuccs(rest->last) - 1; k >= 0; k--)
        for (i = ir_succ(rest->last, k)->first; i->op == IR_PHI; i = i->next)
            for (v = 0; v < i->x.phi->n; v++)
                if (i->x.phi->preds[v] == b)
                    i->x.phi->preds[v] = rest;
    map = NEWN(&tmpmem, int, g->nvregs + 1);
    for (p = g->blocks; p; p = p->next)
        if (p->id >= nblocks)
            nblocks = p->id + 1;
    blocks = NEWN(&tmpmem, struct block *, nblocks);
    for (k = 0; k < g->nslots; k++) {
        struct slot *s = &g->slots[k];
        v = new_slot(f, s->size, s->align, s->mty);
        s = &f->slots[v];
        *s = g->slots[k];
        s->is_temp = s->busy = 0;
    }
    for (v = 0; v < g->nvregs; v++)
        map[v] = -1;
    for (p = g->blocks; p; p = p->next) {
        at = opt_block(f, at, b->depth + p->depth);
        blocks[p->id] = at;
        for (i = p->first; i; i = i->next)
            if (i->dst >= 0)
                map[i->dst] = i->op == IR_PARAM ? call->x.call->args[i->imm] : new_vreg(f, i->ty);
    }
    if (call->dst >= 0) {
        result = new_ins(irmem, IR_PHI);
        result->ty = call->ty;
        result->dst = call->dst;
        result->loc = call->loc;
        result->x.phi = NEW(irmem, struct ir_phi);
        ir_insert_before(rest, rest->first, result);
    }
    for (p = g->blocks; p; p = p->next)
        for (i = p->first; i; i = i->next) {
            struct block *q = blocks[p->id];
            if (i->op == IR_PARAM)
                continue;
            if (i->op == IR_RET) {
                j = new_ins(irmem, IR_JMP);
                j->loc = i->loc;
                j->t = rest;
                ir_append(q, j);
                if (result)
                    phi_add(result, q, i->a >= 0 ? map[i->a] : zero(f, q, j, call->ty));
                continue;
            }
            n = ins_copy(i);
            ir_uses(n, rename_vreg, NULL);
            if (n->dst >= 0)
                n->dst = map[n->dst];
            if (n->op == IR_SLOT)
                n->slot += slot0;
            if (n->t)
                n->t = blocks[n->t->id];
            if (n->f)
                n->f = blocks[n->f->id];
            if (n->op == IR_PHI)
                for (k = 0; k < n->x.phi->n; k++)
                    n->x.phi->preds[k] = blocks[n->x.phi->preds[k]->id];
            if (n->op == IR_SWITCH)
                for (k = 0; k < n->x.sw->n; k++)
                    n->x.sw->cases[k].blk = blocks[n->x.sw->cases[k].blk->id];
            ir_append(q, n);
        }
    ir_remove(b, call);
    j = new_ins(irmem, IR_JMP);
    j->loc = call->loc;
    j->t = blocks[g->blocks->id];
    ir_append(b, j);
    if (result && result->x.phi->n == 0) {      /* never returns: 'rest' is unreachable */
        ir_remove(rest, result);
        zero(f, rest, rest->first, call->ty);
        rest->first->dst = call->dst;
    }
    return rest;
}

/* Returns the number of calls replaced. */
int inline_calls(struct ir_func *f)
{
    struct block *b, *next;
    struct ins *i, *after;
    int n = 0, size;

    if (f->calls_setjmp)
        return 0;
    for (b = f->blocks; b && n == 0; b = b->next)       /* is there anything to do? */
        for (i = b->first; i; i = i->next)
            n += i->op == IR_CALL && i->sym && i->sym->fn && i->sym->fn != f && i->sym->optimised;
    if (n == 0)
        return 0;
    n = 0;
    pass_frequencies(f);
    for (b = f->blocks; b; b = next) {
        next = b->next;
        for (i = b->first; i; i = after) {
            after = i->next;
            if (i->op != IR_CALL || !i->sym || !i->sym->fn || i->sym->fn == f || !i->sym->optimised)
                continue;
            size = body_size(i->sym);
            if (size < 0 || !wanted(f, b, i, size) || !matches(i, i->sym->fn))
                continue;
            next = expand(f, b, i);     /* go on after the inlined code */
            n++;
            break;
        }
    }
    if (n)
        ir_cfg(f, irmem);
    return n;
}

/* ---- the unit --------------------------------------------------------- */

static void count_symbols(struct symbol *unit)
{
    struct symbol *s;
    struct reloc *r;
    struct block *b;
    struct ins *i;

    for (s = unit; s; s = s->all_next) {
        if (s->init)
            for (r = s->init->relocs; r; r = r->next)
                r->sym->address_taken = 1;
        if (!s->fn)
            continue;
        for (b = s->fn->blocks; b; b = b->next)
            for (i = b->first; i; i = i->next)
                if (i->op == IR_CALL && i->sym)
                    i->sym->ncalls++;
                else if (i->sym)
                    i->sym->address_taken = 1;
    }
}

/* Callees before callers; calls inside a cycle are not inlined. */
static struct symbol **stack;
static int nstack, capstack;

static void push(struct symbol *s)
{
    if (nstack == capstack) {
        capstack = capstack ? capstack * 2 : 256;
        stack = xrealloc(stack, (size_t)capstack * sizeof *stack);
    }
    stack[nstack++] = s;
    s->visited = 1;
}

/* A function called by s that nobody has looked at yet. */
static struct symbol *new_callee(struct symbol *s)
{
    struct block *b;
    struct ins *i;

    for (b = s->fn->blocks; b; b = b->next)
        for (i = b->first; i; i = i->next)
            if (i->op == IR_CALL && i->sym && i->sym->fn && !i->sym->visited)
                return i->sym;
    return NULL;
}

void bottom_up(struct symbol *unit, void (*work)(struct ir_func *f))
{
    struct symbol *s, *c;

    count_symbols(unit);
    for (s = unit; s; s = s->all_next) {
        if (!s->fn || s->visited)
            continue;
        push(s);
        while (nstack > 0) {
            c = new_callee(stack[nstack - 1]);
            if (c) {
                push(c);
                continue;
            }
            c = stack[--nstack];
            work(c->fn);
            c->optimised = 1;
        }
    }
}
