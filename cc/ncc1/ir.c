/* IR data structures: construction, control-flow graph, dump, verifier.
 * The language is described in cc/docs/IR.md. */
#include <string.h>
#include "ncc1.h"

const char *const irop_name[IR_NOPS] = {
    "nop", "const", "slot", "sym", "copy", "add", "sub", "mul", "divs", "divu", "rems", "remu",
    "and", "or", "xor", "shl", "shrs", "shru", "neg", "not", "mulhu", "fadd", "fsub", "fmul",
    "fdiv", "fneg", "eq", "ne", "lts", "les", "ltu", "leu", "feq", "fne", "flt", "fle", "fgt",
    "fge", "sext8", "zext8", "sext16", "zext16", "sext", "zext", "trunc", "stof", "utof", "ftos",
    "ftou", "fconv", "bitcast", "load", "store", "memcpy", "memzero", "call", "param", "vastart",
    "alloca", "stacksave", "stackrestore", "frameaddr", "phi", "jmp", "br", "switch", "ret", "trap"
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
    case IR_STORE: case IR_MEMCPY: case IR_MEMZERO: case IR_CALL: case IR_ALLOCA:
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
    case IR_AND: case IR_OR: case IR_XOR: case IR_MULHU:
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
            check_ins(i);
        }
    }
}
