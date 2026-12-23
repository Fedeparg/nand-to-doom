/* Memory references: which object an address belongs to, what may overlap what.
 * The model is conservative: types are never used, only the identity of objects.
 *  - different slots, different symbols, a slot and a symbol do not overlap;
 *  - a pointer of unknown origin may point to any symbol and to the slots whose
 *    address escapes. */
#include <string.h>
#include "opt.h"

static struct ir_func *fn;
static struct defs *du;
static uint8_t *escapes;                /* by slot */

/* ---- escape analysis -------------------------------------------------- */

static int *slot_base;                  /* slot + 1 a vreg points into, or 0 */
static int nbases;                      /* vregs known to slot_base */
#define ANYTHING (-2)                   /* 'var' of a pointer we know nothing about */

struct escape_ctx {
    struct ins *i;
};

static void escape_use(int *v, void *ctx)
{
    struct ins *i = ((struct escape_ctx *)ctx)->i;

    if (!slot_base[*v])
        return;
    switch (i->op) {
    case IR_LOAD: case IR_MEMZERO: case IR_MEMCPY: case IR_EQ: case IR_NE: case IR_LTU: case IR_LEU:
        return;
    case IR_STORE:
        if (v == &i->a)
            return;
        break;
    case IR_ADD: case IR_COPY:
        if (i->ty == IT_I32 && !(i->b >= 0 && slot_base[i->a] && slot_base[i->b])) {
            slot_base[i->dst] = slot_base[*v];
            return;
        }
        break;
    case IR_SUB:
        if (v == &i->a && !slot_base[i->b]) {
            slot_base[i->dst] = slot_base[*v];
            return;
        }
        break;
    default:
        break;
    }
    escapes[slot_base[*v] - 1] = 1;
}

/* Needs SSA form and cfg_analyse(): definitions are visited before their uses. */
void mem_analyse(struct ir_func *f, struct defs *d)
{
    struct escape_ctx c;
    int k, round;

    fn = f;
    du = d;
    escapes = NEWN(&tmpmem, uint8_t, f->nslots + 1);
    slot_base = NEWN(&tmpmem, int, f->nvregs + 1);
    nbases = f->nvregs;
    /* Twice: a phi reads values that are defined after it (around a loop), and
     * slot_base is complete only after the first round. */
    for (round = 0; round < 2; round++)
        for (k = 0; k < cfg.n; k++)
            for (c.i = cfg.rpo[k]->first; c.i; c.i = c.i->next) {
                if (c.i->op == IR_SLOT)
                    slot_base[c.i->dst] = c.i->slot + 1;
                else
                    ir_uses(c.i, escape_use, &c);
            }
    for (k = 0; k < f->nslots; k++)
        if (f->slots[k].is_volatile || f->calls_setjmp)
            escapes[k] = 1;
}

int slot_escapes(int slot)
{
    return escapes[slot];
}

/* ---- references ------------------------------------------------------- */

/* Could the object be another one in disguise, or have a size unknown to us (the
 * linker's section symbols are declared as arrays without a length)? */
static int unreliable(struct symbol *s)
{
    return s->is_weak || s->alias || s->kind == SYM_FUNC || !is_complete(s->type)
        || (!s->defined && type_size(s->type) == 0);
}

static struct ref find_ref(int addr, uint32_t off, uint32_t size, int *budget)
{
    struct ref r;
    int v = addr, k;

    r.kind = REF_PTR;
    r.sym = NULL;
    r.var = -1;
    r.off = off;
    r.size = size;
    while (--*budget > 0) {
        struct ins *d = du->def[v], *x;
        if (!d)
            break;
        if (d->op == IR_SLOT) {
            r.kind = REF_SLOT;
            r.id = d->slot;
            r.off += (uint32_t)(d->imm & 0xffffffffu);
            return r;
        }
        if (d->op == IR_SYM) {
            if (unreliable(d->sym))
                break;
            r.kind = REF_SYM;
            r.id = 0;
            r.sym = d->sym;
            r.off += (uint32_t)(d->imm & 0xffffffffu);
            return r;
        }
        if (d->op == IR_COPY) {
            v = d->a;
            continue;
        }
        if (d->op != IR_ADD)
            break;
        if ((x = du->def[d->b]) != NULL && x->op == IR_CONST) {
            r.off += (uint32_t)(x->imm & 0xffffffffu);
            v = d->a;
            continue;
        }
        /* a known object plus a variable: r.var and r.off give the position */
        for (k = 0; k < 2; k++) {
            struct ref o = find_ref(k ? d->b : d->a, 0, size, budget);
            if (o.kind != REF_PTR) {
                o.var = v;
                o.off = r.off;
                return o;
            }
        }
        break;
    }
    r.id = v;
    if (v >= nbases) {
        r.var = ANYTHING;
    } else if (slot_base[v]) {          /* gave up on the way to a slot */
        r.kind = REF_SLOT;
        r.id = slot_base[v] - 1;
        r.var = v;
    }
    return r;
}

struct ref mem_ref(int addr, uint32_t off, uint32_t size)
{
    int budget = 12;

    return find_ref(addr, off, size, &budget);
}

static int same_base(const struct ref *a, const struct ref *b)
{
    return a->kind == b->kind && a->id == b->id && a->sym == b->sym && a->var == b->var;
}

int same_place(const struct ref *a, const struct ref *b)
{
    return same_base(a, b) && a->off == b->off && a->size == b->size;
}

int constant_object(const struct symbol *s)
{
    struct type *t = s->type;

    if (s->is_string)
        return 1;
    while (t->kind == TY_ARRAY)
        t = t->base;
    return (t->quals & (Q_CONST | Q_VOLATILE)) == Q_CONST;
}

int may_alias(const struct ref *a, const struct ref *b)
{
    const struct ref *t;

    if (a->var == ANYTHING || b->var == ANYTHING)
        return !same_base(a, b) || b->off - a->off < a->size || a->off - b->off < b->size;
    if (same_base(a, b))                /* distances are exact, modulo 2^32 */
        return b->off - a->off < a->size || a->off - b->off < b->size;
    if (a->kind != REF_PTR && b->kind != REF_PTR)
        return a->kind == b->kind && a->id == b->id && a->sym == b->sym
            && (a->var >= 0 || b->var >= 0);
    if (a->kind != REF_PTR) {
        t = a;
        a = b;
        b = t;
    }
    /* a is a pointer */
    if (b->kind == REF_SLOT)
        return escapes[b->id];
    if (b->kind == REF_SYM)
        return !constant_object(b->sym);
    return 1;
}

int call_may_write(const struct ref *r)
{
    if (r->kind == REF_SLOT)
        return escapes[r->id];
    return !(r->kind == REF_SYM && constant_object(r->sym));
}

int call_may_read(const struct ref *r)
{
    return r->kind != REF_SLOT || escapes[r->id];
}

int always_valid(const struct ref *r)
{
    if (r->var >= 0)
        return 0;
    if (r->kind == REF_SLOT)
        return r->size <= fn->slots[r->id].size && r->off <= fn->slots[r->id].size - r->size;
    if (r->kind == REF_SYM) {
        uint32_t size = type_size(r->sym->type);
        return r->size <= size && r->off <= size - r->size;
    }
    return 0;
}
