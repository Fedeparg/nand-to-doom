/* IR data structures: construction, control-flow graph, dump, verifier.
 * The language is described in cc/docs/IR.md. */
#include <string.h>
#include "ncc1.h"

const char *const irop_name[IR_NOPS] = {
    "nop", "const", "slot", "sym", "copy", "add", "sub", "mul", "divs", "divu", "rems", "remu",
    "and", "or", "xor", "shl", "shrs", "shru", "neg", "not", "mulhu", "mulhs", "fadd", "fsub", "fmul",
    "fdiv", "fneg", "eq", "ne", "lts", "les", "ltu", "leu", "feq", "fne", "flt", "fle", "fgt",
    "fge", "sext8", "zext8", "sext16", "zext16", "sext", "zext", "trunc", "stof", "utof", "ftos",
    "ftou", "fconv", "bitcast", "load", "store", "memcpy", "memzero", "call", "param", "vastart",
    "alloca", "stacksave", "stackrestore", "hi", "frameaddr", "phi", "jmp", "br", "switch", "ret", "trap"
};

static const char *const type_names[] = {"void", "i32", "i64", "f32", "f64"};
static const char *const mem_names[] = {"none", "s8", "u8", "s16", "u16", "i32", "i64", "f32", "f64"};

int mt_size(int mty)
{
    static const uint8_t size[] = {0, 1, 1, 2, 2, 4, 8, 4, 8};
    return size[mty];
}

int mt_itype(int mty)
{
    static const uint8_t it[] = {IT_VOID, IT_I32, IT_I32, IT_I32, IT_I32, IT_I32, IT_I64, IT_F32,
                                 IT_F64};
    return it[mty];
}

struct ins *new_ins(struct arena *a, int op)
{
    struct ins *i = NEW(a, struct ins);

    i->op = (uint8_t)op;
    i->dst = i->dst2 = i->a = i->b = -1;
    i->slot = -1;
    return i;
}

void ir_append(struct block *b, struct ins *i)
{
    i->prev = b->last;
    i->next = NULL;
    if (b->last)
        b->last->next = i;
    else
        b->first = i;
    b->last = i;
}

void ir_insert_before(struct block *b, struct ins *pos, struct ins *i)
{
    if (!pos) {
        ir_append(b, i);
        return;
    }
    i->next = pos;
    i->prev = pos->prev;
    if (pos->prev)
        pos->prev->next = i;
    else
        b->first = i;
    pos->prev = i;
}

void ir_remove(struct block *b, struct ins *i)
{
    if (i->prev)
        i->prev->next = i->next;
    else
        b->first = i->next;
    if (i->next)
        i->next->prev = i->prev;
    else
        b->last = i->prev;
    i->prev = i->next = NULL;
}

int new_vreg(struct ir_func *f, int ty)
{
    if (f->nvregs == f->capvregs) {
        f->capvregs = f->capvregs ? f->capvregs * 2 : 64;
        f->vtypes = xrealloc(f->vtypes, (size_t)f->capvregs);
    }
    f->vtypes[f->nvregs] = (uint8_t)ty;
    return f->nvregs++;
}

int new_slot(struct ir_func *f, uint32_t size, uint32_t align, int mty)
{
    struct slot *s;

    if (f->nslots == f->capslots) {
        f->capslots = f->capslots ? f->capslots * 2 : 16;
        f->slots = xrealloc(f->slots, (size_t)f->capslots * sizeof *f->slots);
    }
    s = &f->slots[f->nslots];
    memset(s, 0, sizeof *s);
    s->size = size;
    s->align = align ? align : 1;
    s->mty = (uint8_t)mty;
    return f->nslots++;
}

struct block *new_block(struct ir_func *f)
{
    struct block *b = NEW(&perm, struct block);

    b->id = f->nblocks++;
    return b;
}

void place_block(struct ir_func *f, struct block *b)
{
    if (f->lastb)
        f->lastb->next = b;
    else
        f->blocks = b;
    f->lastb = b;
}

/* ---- control flow ----------------------------------------------------- */

int ir_nsuccs(struct ins *t)
{
    switch (t->op) {
    case IR_JMP: return 1;
    case IR_BR: return 2;
    case IR_SWITCH: return t->x.sw->n + 1;
    default: return 0;
    }
}

struct block *ir_succ(struct ins *t, int i)
{
    if (t->op == IR_SWITCH)
        return i == 0 ? t->t : t->x.sw->cases[i - 1].blk;
    return i == 0 ? t->t : t->f;
}

/* Bring the arguments of b's phis into the order of its predecessor list and drop
 * those of edges that are gone. */
static void order_phis(struct block *b, struct arena *a)
{
    struct ins *i;
    int k;

    for (k = 0; k < b->npreds; k++)
        b->preds[k]->mark = k;
    for (i = b->first; i->op == IR_PHI; i = i->next) {
        struct ir_phi *p = i->x.phi;
        int *args = NEWN(a, int, b->npreds + 1);
        for (k = 0; k < b->npreds; k++)
            args[k] = -1;
        for (k = 0; k < p->n; k++) {
            struct block *q = p->preds[k];
            if (q->mark >= 0 && q->mark < b->npreds && b->preds[q->mark] == q)
                args[q->mark] = p->args[k];
        }
        p->n = b->npreds;
        p->args = args;
        p->preds = b->preds;
    }
    for (k = 0; k < b->npreds; k++)
        b->preds[k]->mark = -1;
}

/* Remove unreachable blocks, renumber the rest in layout order, compute the
 * predecessor lists (a block branching twice to the same target counts once). */
void ir_cfg(struct ir_func *f, struct arena *a)
{
    struct block *b, **p, **stack;
    int sp = 0, i, n, id = 0;

    for (b = f->blocks; b; b = b->next) {
        b->mark = 0;
        b->npreds = 0;
        id++;
    }
    stack = NEWN(a, struct block *, id + 1);
    stack[sp++] = f->blocks;
    f->blocks->mark = 1;
    while (sp > 0) {
        b = stack[--sp];
        n = ir_nsuccs(b->last);
        for (i = 0; i < n; i++) {
            struct block *s = ir_succ(b->last, i);
            if (!s->mark) {
                s->mark = 1;
                stack[sp++] = s;
            }
        }
    }
    id = 0;
    for (p = &f->blocks; (b = *p) != NULL;) {
        if (b->mark) {
            b->id = id++;
            b->mark = -1;
            f->lastb = b;
            p = &b->next;
        } else {
            *p = b->next;
        }
    }
    f->nblocks = id;
    for (b = f->blocks; b; b = b->next) {       /* count, using mark to skip duplicates */
        n = ir_nsuccs(b->last);
        for (i = 0; i < n; i++) {
            struct block *s = ir_succ(b->last, i);
            if (s->mark != b->id) {
                s->mark = b->id;
                s->npreds++;
            }
        }
    }
    for (b = f->blocks; b; b = b->next) {
        b->preds = NEWN(a, struct block *, b->npreds + 1);
        b->npreds = 0;
        b->mark = -1;
    }
    for (b = f->blocks; b; b = b->next) {
        n = ir_nsuccs(b->last);
        for (i = 0; i < n; i++) {
            struct block *s = ir_succ(b->last, i);
            if (s->mark != b->id) {
                s->mark = b->id;
                s->preds[s->npreds++] = b;
            }
        }
    }
    if (f->ssa) {
        for (b = f->blocks; b; b = b->next)
            b->mark = -1;
        for (b = f->blocks; b; b = b->next)
            if (b->first->op == IR_PHI)
                order_phis(b, a);
    }
}

/* Call fn on every vreg operand read by i. */
void ir_uses(struct ins *i, void (*fn)(int *v, void *ctx), void *ctx)
{
    int k;

    if (i->a >= 0)
        fn(&i->a, ctx);
    if (i->b >= 0)
        fn(&i->b, ctx);
    if (i->op == IR_CALL) {
        for (k = 0; k < i->x.call->nargs; k++)
            fn(&i->x.call->args[k], ctx);
    } else if (i->op == IR_PHI) {
        for (k = 0; k < i->x.phi->n; k++)
            fn(&i->x.phi->args[k], ctx);
    }
}

int ir_is_pure(struct ins *i)
{
    switch (i->op) {
    case IR_LOAD:
        return !(i->flags & INS_VOLATILE);
    case IR_CALL:
        return (i->flags & INS_PURE) != 0;
    case IR_STORE: case IR_MEMCPY: case IR_MEMZERO: case IR_ALLOCA:
    case IR_STACKRESTORE: case IR_STACKSAVE:
        return 0;
    default:
        return i->op < IR_TERMINATORS;
    }
}

/* ---- dump ------------------------------------------------------------- */

static void dump_hex(struct buf *b, uint64_t v)
{
    if (v >> 32)
        buf_fmt(b, "0x%x:%x", (unsigned)(v >> 32), (unsigned)(v & 0xffffffffu));
    else
        buf_fmt(b, "%u", (unsigned)v);
}

static void dump_ins(struct ins *i, struct buf *b)
{
    int k;

    buf_puts(b, "    ");
    if (i->dst >= 0) {
        buf_fmt(b, "v%d", i->dst);
        if (i->dst2 >= 0)
            buf_fmt(b, ":v%d", i->dst2);
        buf_puts(b, " = ");
    }
    buf_puts(b, irop_name[i->op]);
    if (i->ty != IT_VOID)
        buf_fmt(b, ".%s", type_names[i->ty]);
    if (i->aty != IT_VOID)
        buf_fmt(b, "(%s)", type_names[i->aty]);
    if (i->mty != MT_NONE)
        buf_fmt(b, " %s", mem_names[i->mty]);
    if (i->flags & INS_VOLATILE)
        buf_puts(b, " volatile");
    switch (i->op) {
    case IR_CONST: case IR_PARAM: case IR_FRAMEADDR:
        buf_putc(b, ' ');
        dump_hex(b, i->imm);
        break;
    case IR_SLOT:
        buf_fmt(b, " s%d+%d", i->slot, (int)(uint32_t)i->imm);
        break;
    case IR_SYM:
        buf_fmt(b, " %s+%d", i->sym->asmname, (int)(uint32_t)i->imm);
        break;
    case IR_LOAD:
        buf_fmt(b, " [v%d+%d]", i->a, (int)(uint32_t)i->imm);
        break;
    case IR_STORE:
        buf_fmt(b, " [v%d+%d], v%d", i->a, (int)(uint32_t)i->imm, i->b);
        break;
    case IR_MEMCPY:
        buf_fmt(b, " [v%d], [v%d], %u", i->a, i->b, (unsigned)i->imm);
        break;
    case IR_MEMZERO:
        buf_fmt(b, " [v%d], %u", i->a, (unsigned)i->imm);
        break;
    case IR_CALL:
        if (i->sym)
            buf_fmt(b, " %s(", i->sym->asmname);
        else
            buf_fmt(b, " v%d(", i->a);
        for (k = 0; k < i->x.call->nargs; k++) {
            if (k == i->x.call->nfixed && i->x.call->variadic)
                buf_puts(b, "... ");
            buf_fmt(b, "v%d%s", i->x.call->args[k], k + 1 < i->x.call->nargs ? ", " : "");
        }
        buf_putc(b, ')');
        break;
    case IR_PHI:
        for (k = 0; k < i->x.phi->n; k++)
            buf_fmt(b, " [b%d: v%d]", i->x.phi->preds[k]->id, i->x.phi->args[k]);
        break;
    case IR_JMP:
        buf_fmt(b, " b%d", i->t->id);
        break;
    case IR_BR:
        buf_fmt(b, " v%d, b%d, b%d", i->a, i->t->id, i->f->id);
        break;
    case IR_SWITCH:
        buf_fmt(b, " v%d, default b%d", i->a, i->t->id);
        for (k = 0; k < i->x.sw->n; k++)
            buf_fmt(b, ", %d: b%d", (int)i->x.sw->cases[k].val, i->x.sw->cases[k].blk->id);
        break;
    default:
        if (i->a >= 0)
            buf_fmt(b, " v%d", i->a);
        if (i->b >= 0)
            buf_fmt(b, ", v%d", i->b);
        break;
    }
    buf_putc(b, '\n');
}

void ir_dump(struct ir_func *f, struct buf *out)
{
    struct block *b;
    struct ins *i;
    int k;

    buf_fmt(out, "func %s(", f->sym->asmname);
    for (k = 0; k < f->nparams; k++)
        buf_fmt(out, "%s%s", k ? ", " : "", type_names[f->ptypes[k]]);
    buf_fmt(out, "%s) %s\n", f->variadic ? ", ..." : "", type_names[f->ret_type]);
    for (k = 0; k < f->nslots; k++) {
        struct slot *s = &f->slots[k];
        buf_fmt(out, "  s%d: size %u align %u", k, (unsigned)s->size, (unsigned)s->align);
        if (s->mty)
            buf_fmt(out, " %s", mem_names[s->mty]);
        if (s->sym && s->sym->name)
            buf_fmt(out, " (%s)", s->sym->name->text);
        buf_putc(out, '\n');
    }
    for (b = f->blocks; b; b = b->next) {
        buf_fmt(out, "  b%d:", b->id);
        if (b->npreds) {
            buf_puts(out, "    ; from");
            for (k = 0; k < b->npreds; k++)
                buf_fmt(out, " b%d", b->preds[k]->id);
        }
        buf_putc(out, '\n');
        for (i = b->first; i; i = i->next)
            dump_ins(i, out);
    }
    buf_putc(out, '\n');
}

/* ---- verifier --------------------------------------------------------- */

static struct ir_func *vf;
static const char *vwhen;

static void bad(struct ins *i, const char *what)
{
    struct buf b;

    b.p = NULL;
    b.len = b.cap = 0;
    ir_dump(vf, &b);
    buf_fmt(&b, "in %s, %s: %s:\n", vf->sym->asmname, vwhen, what);
    if (i)
        dump_ins(i, &b);
    buf_putc(&b, 0);
    fatal("IR verifier\n%s", (const char *)b.p);
}

static void check_use(int *v, void *ctx)
{
    struct ins *i = ctx;
    if (*v >= vf->nvregs)
        bad(i, "operand out of range");
}

static int vt(int v)
{
    return v < 0 ? IT_VOID : vf->vtypes[v];
}

static void check_ins(struct ins *i)
{
    ir_uses(i, check_use, i);
    if (i->dst >= vf->nvregs || i->dst2 >= vf->nvregs)
        bad(i, "result out of range");
    if (i->dst >= 0 && i->op != IR_CALL && vt(i->dst) != i->ty)
        bad(i, "result type");
    switch (i->op) {
    case IR_ADD: case IR_SUB: case IR_MUL: case IR_DIVS: case IR_DIVU: case IR_REMS: case IR_REMU:
    case IR_AND: case IR_OR: case IR_XOR: case IR_MULHU: case IR_MULHS:
        if ((i->ty != IT_I32 && i->ty != IT_I64) || vt(i->a) != i->ty || vt(i->b) != i->ty)
            bad(i, "operand types");
        break;
    case IR_SHL: case IR_SHRS: case IR_SHRU:
        if ((i->ty != IT_I32 && i->ty != IT_I64) || vt(i->a) != i->ty || vt(i->b) != IT_I32)
            bad(i, "operand types");
        break;
    case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV:
        if ((i->ty != IT_F32 && i->ty != IT_F64) || vt(i->a) != i->ty || vt(i->b) != i->ty)
            bad(i, "operand types");
        break;
    case IR_COPY: case IR_NEG: case IR_NOT: case IR_FNEG:
        if (vt(i->a) != i->ty)
            bad(i, "operand type");
        break;
    case IR_EQ: case IR_NE: case IR_LTS: case IR_LES: case IR_LTU: case IR_LEU:
        if (i->ty != IT_I32 || (i->aty != IT_I32 && i->aty != IT_I64) || vt(i->a) != i->aty
            || vt(i->b) != i->aty)
            bad(i, "operand types");
        break;
    case IR_FEQ: case IR_FNE: case IR_FLT: case IR_FLE: case IR_FGT: case IR_FGE:
        if (i->ty != IT_I32 || (i->aty != IT_F32 && i->aty != IT_F64) || vt(i->a) != i->aty
            || vt(i->b) != i->aty)
            bad(i, "operand types");
        break;
    case IR_LOAD:
        if (vt(i->a) != IT_I32 || i->ty != mt_itype(i->mty))
            bad(i, "load types");
        break;
    case IR_STORE:
        if (vt(i->a) != IT_I32 || vt(i->b) != mt_itype(i->mty))
            bad(i, "store types");
        break;
    case IR_MEMCPY:
        if (vt(i->a) != IT_I32 || vt(i->b) != IT_I32)
            bad(i, "operand types");
        break;
    case IR_MEMZERO: case IR_BR: case IR_SWITCH: case IR_ALLOCA: case IR_STACKRESTORE:
        if (vt(i->a) != IT_I32)
            bad(i, "operand type");
        break;
    case IR_SLOT:
        if (i->slot < 0 || i->slot >= vf->nslots)
            bad(i, "slot number");
        break;
    default:
        break;
    }
}

/* SSA form: one definition per vreg, before every use on every path; a phi has one
 * argument per predecessor. Dominators are recomputed here, independently of optcfg.c. */
static struct ins **vdef;
static struct block **vblk;
static int *vpos;
static struct block **vidom;            /* by block id */

static int vdominates(struct block *a, struct block *b)
{
    while (b->id > 0 && b != a)
        b = vidom[b->id];
    return a == b;
}

static void ssa_use(struct ins *i, struct block *b, int pos, int v)
{
    if (!vdef[v])
        bad(i, "operand without a definition");
    if (vblk[v] == b ? vpos[v] >= pos : !vdominates(vblk[v], b))
        bad(i, "operand not defined on every path");
}

struct ssa_ctx {
    struct ins *i;
    struct block *b;
    int pos;
};

static void ssa_operand(int *v, void *ctx)
{
    struct ssa_ctx *c = ctx;

    ssa_use(c->i, c->b, c->pos, *v);
}

static void find_vidom(struct ir_func *f)
{
    struct block **all = NEWN(&tmpmem, struct block *, f->nblocks), **order, **stack, *b;
    int *next = NEWN(&tmpmem, int, f->nblocks), *num = NEWN(&tmpmem, int, f->nblocks);
    int n = 0, sp = 0, changed, k, j;

    order = NEWN(&tmpmem, struct block *, f->nblocks);
    stack = NEWN(&tmpmem, struct block *, f->nblocks);
    vidom = NEWN(&tmpmem, struct block *, f->nblocks);
    for (b = f->blocks; b; b = b->next) {
        all[b->id] = b;
        num[b->id] = -1;
    }
    stack[sp++] = f->blocks;
    num[0] = 0;
    while (sp > 0) {                    /* postorder */
        b = stack[sp - 1];
        if (next[b->id] < ir_nsuccs(b->last)) {
            struct block *s = ir_succ(b->last, next[b->id]++);
            if (num[s->id] < 0) {
                num[s->id] = 0;
                stack[sp++] = s;
            }
        } else {
            sp--;
            num[b->id] = n;
            order[n++] = b;
        }
    }
    vidom[0] = f->blocks;
    do {
        changed = 0;
        for (k = n - 2; k >= 0; k--) {
            struct block *d = NULL;
            b = order[k];
            for (j = 0; j < b->npreds; j++) {
                struct block *p = b->preds[j];
                if (!vidom[p->id])
                    continue;
                if (!d) {
                    d = p;
                    continue;
                }
                while (d != p) {
                    while (num[d->id] < num[p->id])
                        d = vidom[d->id];
                    while (num[p->id] < num[d->id])
                        p = vidom[p->id];
                }
            }
            if (vidom[b->id] != d) {
                vidom[b->id] = d;
                changed = 1;
            }
        }
    } while (changed);
}

static void verify_ssa(struct ir_func *f)
{
    struct block *b;
    struct ins *i;
    struct ssa_ctx c;
    int k;

    if (f->blocks->npreds)
        bad(NULL, "the entry block has predecessors");
    find_vidom(f);
    vdef = NEWN(&tmpmem, struct ins *, f->nvregs + 1);
    vblk = NEWN(&tmpmem, struct block *, f->nvregs + 1);
    vpos = NEWN(&tmpmem, int, f->nvregs + 1);
    for (b = f->blocks; b; b = b->next)
        for (i = b->first, k = 1; i; i = i->next, k++) {
            int d = i->dst, n;
            for (n = 0; n < 2; n++, d = i->dst2) {
                if (d < 0)
                    continue;
                if (vdef[d])
                    bad(i, "second definition of a vreg");
                vdef[d] = i;
                vblk[d] = b;
                vpos[d] = i->op == IR_PHI ? 0 : k;
            }
        }
    for (b = f->blocks; b; b = b->next)
        for (i = b->first, k = 1; i; i = i->next, k++) {
            if (i->op == IR_PHI) {
                struct ir_phi *p = i->x.phi;
                int n;
                if (i != b->first && i->prev->op != IR_PHI)
                    bad(i, "phi after other instructions");
                if (p->n != b->npreds)
                    bad(i, "number of phi arguments");
                for (n = 0; n < p->n; n++) {
                    if (p->preds[n] != b->preds[n] || p->args[n] < 0)
                        bad(i, "phi argument for an unknown edge");
                    if (vt(p->args[n]) != i->ty)
                        bad(i, "phi types");
                    ssa_use(i, p->preds[n], 0x7fffffff, p->args[n]);
                }
                continue;
            }
            c.i = i;
            c.b = b;
            c.pos = k;
            ir_uses(i, ssa_operand, &c);
        }
    arena_reset(&tmpmem);
}

void ir_verify(struct ir_func *f, const char *when)
{
    struct block *b;
    struct ins *i;

    vf = f;
    vwhen = when;
    for (b = f->blocks; b; b = b->next) {
        if (!b->last || b->last->op < IR_TERMINATORS)
            bad(b->last, "block without a terminator");
        for (i = b->first; i; i = i->next) {
            if (i->op >= IR_TERMINATORS && i != b->last)
                bad(i, "terminator inside a block");
            if (i->next && i->next->prev != i)
                bad(i, "broken links");
            if (i->op == IR_PHI && !f->ssa)
                bad(i, "phi outside SSA form");
            check_ins(i);
        }
    }
    if (f->ssa)
        verify_ssa(f);
}

/* ---- addresses -------------------------------------------------------- */

struct access_ctx {
    struct ins *i;
    int64_t *off;
};

static void note_access(int *v, void *ctx)
{
    struct access_ctx *c = ctx;
    int64_t k = (c->i->op == IR_LOAD || c->i->op == IR_STORE) && v == &c->i->a
        ? (int64_t)(c->i->imm & 0xffffffffu) : -2;

    if (c->off[*v] == -1)
        c->off[*v] = k;
    else if (c->off[*v] != k)
        c->off[*v] = -2;
}

/* For every vreg: if it is only used as the address of loads and stores, all with the
 * same offset, that offset; else a negative number. */
int64_t *ir_access_offsets(struct ir_func *f, struct arena *a)
{
    struct access_ctx c;
    struct block *b;
    int k;

    c.off = NEWN(a, int64_t, f->nvregs + 1);
    for (k = 0; k < f->nvregs; k++)
        c.off[k] = -1;
    for (b = f->blocks; b; b = b->next)
        for (c.i = b->first; c.i; c.i = c.i->next)
            ir_uses(c.i, note_access, &c);
    return c.off;
}
