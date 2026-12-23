/* Objects in the frame: splitting structures into scalars for mem2reg, and removing
 * stores that nobody reads. Both on lowered SSA. */
#include <string.h>
#include "opt.h"

static struct defs du;

/* ---- splitting -------------------------------------------------------- */

struct piece {
    struct piece *next;
    uint32_t off;
    int size;
    int mty;                            /* of the loads, or of the stores if there are none */
    int loaded;
    int slot;                           /* its own slot, or -1 */
};

static struct piece **pieces;           /* by slot */

static struct piece *find_piece(int slot, uint32_t off)
{
    struct piece *p;

    for (p = pieces[slot]; p; p = p->next)
        if (p->off == off)
            return p;
    return NULL;
}

static void note(int slot, uint32_t off, struct ins *i)
{
    struct piece *p = find_piece(slot, off);
    int load = i->op == IR_LOAD;

    if (!p) {
        p = NEW(&tmpmem, struct piece);
        p->off = off;
        p->size = mt_size(i->mty);
        p->mty = i->mty;
        p->loaded = load;
        p->next = pieces[slot];
        pieces[slot] = p;
        return;
    }
    if (p->size != mt_size(i->mty) || (i->flags & INS_VOLATILE)) {
        p->size = -1;
    } else if (load) {
        if (p->loaded && p->mty != i->mty)
            p->size = -1;
        p->loaded = 1;
        p->mty = i->mty;
    }
}

/* Slot and offset i accesses if its address is known, else NULL. */
static struct ins *slot_access(struct ins *i, uint32_t *off)
{
    struct ins *d;

    if ((i->op != IR_LOAD && i->op != IR_STORE) || i->a >= du.cap || !(d = du.def[i->a]) || d->op != IR_SLOT)
        return NULL;
    *off = (uint32_t)((d->imm + i->imm) & 0xffffffffu);
    return d;
}

/* Is v only the address of loads and stores? */
struct ctx {
    struct ins *i;
    uint8_t *bad;
};

static void other_use(int *v, void *ctx)
{
    struct ctx *c = ctx;
    struct ins *d = du.def[*v];

    if (d && d->op == IR_SLOT && !((c->i->op == IR_LOAD || c->i->op == IR_STORE) && v == &c->i->a))
        c->bad[d->slot] = 1;
}

void pass_split_slots(struct ir_func *f)
{
    struct block *b;
    struct ins *i, *d, *a;
    struct ctx c;
    struct piece *p, *q;
    uint32_t off;
    int k, n = f->nslots, any = 0;

    if (n == 0 || f->calls_setjmp)
        return;
    find_defs(f, &du);
    c.bad = NEWN(&tmpmem, uint8_t, n);
    pieces = NEWN(&tmpmem, struct piece *, n);
    for (b = f->blocks; b; b = b->next)
        for (c.i = b->first; c.i; c.i = c.i->next)
            ir_uses(c.i, other_use, &c);
    for (b = f->blocks; b; b = b->next)
        for (i = b->first; i; i = i->next)
            if ((d = slot_access(i, &off)) != NULL && !c.bad[d->slot])
                note(d->slot, off, i);
    for (k = 0; k < n; k++) {
        if (c.bad[k] || f->slots[k].is_volatile || f->slots[k].is_incoming)
            pieces[k] = NULL;
        for (p = pieces[k]; p; p = p->next)     /* pieces that overlap stay together */
            for (q = p->next; q; q = q->next) {
                int ps = p->size < 0 ? 4 : p->size, qs = q->size < 0 ? 4 : q->size;
                if (p->off < q->off + (uint32_t)qs && q->off < p->off + (uint32_t)ps)
                    p->size = q->size = -1;
            }
        for (p = pieces[k]; p; p = p->next) {
            p->slot = -1;
            if (p->size > 0 && (p->off & (uint32_t)(p->size - 1)) == 0) {
                p->slot = new_slot(f, (uint32_t)p->size, (uint32_t)p->size, p->mty);
                any = 1;
            }
        }
    }
    if (!any)
        return;
    opt_did |= DID_SPLIT;
    for (b = f->blocks; b; b = b->next)
        for (i = b->first; i; i = i->next) {
            if (!(d = slot_access(i, &off)) || d->slot >= n)
                continue;
            p = find_piece(d->slot, off);
            if (!p || p->slot < 0)
                continue;
            a = new_ins(irmem, IR_SLOT);
            a->ty = IT_I32;
            a->dst = new_vreg(f, IT_I32);
            a->slot = p->slot;
            a->loc = i->loc;
            ir_insert_before(b, i, a);
            i->a = a->dst;
            i->imm = 0;
            i->mty = (uint8_t)p->mty;
        }
}

/* ---- dead stores ------------------------------------------------------ */

#define MAXPENDING 24

/* Places that will be written before they are read, going backwards through a block. */
static struct ref pending[MAXPENDING];
static int npending;

static int covers(const struct ref *a, const struct ref *b)     /* does a contain b? */
{
    return a->kind == b->kind && a->id == b->id && a->sym == b->sym && a->var == b->var
        && b->off - a->off <= a->size && a->size - (b->off - a->off) >= b->size;
}

static void read_by(const struct ref *r)
{
    int k, n = 0;

    for (k = 0; k < npending; k++)
        if (!may_alias(&pending[k], r))
            pending[n++] = pending[k];
    npending = n;
}

void pass_dead_stores(struct ir_func *f)
{
    uint8_t *loaded;                    /* by slot: may be read somewhere */
    struct block *b;
    struct ins *i, *prev;
    struct ref r;
    int k, n;

    cfg_analyse(f);
    find_defs(f, &du);
    mem_analyse(f, &du);
    loaded = NEWN(&tmpmem, uint8_t, f->nslots + 1);
    for (k = 0; k < f->nslots; k++)
        loaded[k] = (uint8_t)(slot_escapes(k) || f->slots[k].is_incoming);
    for (b = f->blocks; b; b = b->next)
        for (i = b->first; i; i = i->next)
            if (i->op == IR_LOAD || i->op == IR_MEMCPY) {
                r = mem_ref(i->op == IR_LOAD ? i->a : i->b, 0, 1);
                if (r.kind == REF_SLOT)
                    loaded[r.id] = 1;
            }
    for (b = f->blocks; b; b = b->next) {
        npending = 0;
        for (i = b->last; i; i = prev) {
            prev = i->prev;
            switch (i->op) {
            case IR_LOAD:
                r = mem_ref(i->a, (uint32_t)(i->imm & 0xffffffffu), (uint32_t)mt_size(i->mty));
                read_by(&r);
                break;
            case IR_STORE:
                if (i->flags & INS_VOLATILE)
                    break;
                r = mem_ref(i->a, (uint32_t)(i->imm & 0xffffffffu), (uint32_t)mt_size(i->mty));
                for (k = 0; k < npending && !covers(&pending[k], &r); k++)
                    ;
                if (k < npending || (r.kind == REF_SLOT && !loaded[r.id])) {
                    ir_remove(b, i);
                    opt_did |= DID_STORES;
                    break;
                }
                if (npending < MAXPENDING)
                    pending[npending++] = r;
                break;
            case IR_CALL:
                if (i->flags & INS_PURE)
                    break;
                for (k = n = 0; k < npending; k++)
                    if (!call_may_read(&pending[k]))
                        pending[n++] = pending[k];
                npending = n;
                break;
            case IR_MEMCPY:
                r = mem_ref(i->b, 0, (uint32_t)i->imm);
                read_by(&r);
                break;
            case IR_ALLOCA: case IR_STACKRESTORE: case IR_STACKSAVE:
                npending = 0;
                break;
            default:
                break;
            }
        }
    }
}
