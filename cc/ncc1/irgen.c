/* AST to IR. Every local lives in a slot and every vreg has one definition, so
 * the result is in SSA form without needing phis (see cc/docs/IR.md). */
#include <stdlib.h>
#include <string.h>
#include "ncc1.h"

static struct ir_func *fn;
static struct block *cur;               /* NULL never: dead code goes to a fresh block */
static loc_t cur_loc;
static int cur_depth;
static struct type *ret_ctype;
static int sret_slot;                   /* holds the hidden result pointer */

static struct {
    struct block *brk, *cont;
    int brk_sp, cont_sp;                /* stack-pointer slots to restore, or -1 */
} jump;

static int has_vla;
static int sp_slot;                     /* slot with the current stack pointer, if has_vla */

static int *temps;                      /* temporary slots in use, a stack */
static int ntemps, captemps;

/* An object in memory: address = vreg base + off. */
struct addr {
    int base;
    uint32_t off;
    uint32_t align;
    int is_volatile;
    struct member *bf;
};

static int gen_expr(struct node *n);
static void gen_stmt(struct stmt *s);
static struct addr gen_addr(struct node *n);
static void gen_init(struct addr *a, struct type *t, struct inititem *items);
static void gen_cond(struct node *n, struct block *t, struct block *f);

/* ---- emission helpers ------------------------------------------------- */

static struct ins *emit(int op, int ty)
{
    struct ins *i = new_ins(&perm, op);

    i->loc = cur_loc;
    i->ty = (uint8_t)ty;
    ir_append(cur, i);
    return i;
}

static struct ins *emit_dst(int op, int ty)
{
    struct ins *i = emit(op, ty);

    i->dst = new_vreg(fn, ty);
    return i;
}

static void start_block(struct block *b)
{
    b->depth = cur_depth;
    place_block(fn, b);
    cur = b;
}

static void terminate(struct ins *t)    /* code after a jump is unreachable */
{
    (void)t;
    start_block(new_block(fn));
}

static void jump_to(struct block *b)
{
    struct ins *i = emit(IR_JMP, IT_VOID);

    i->t = b;
}

static void branch(int v, struct block *t, struct block *f)
{
    struct ins *i = emit(IR_BR, IT_VOID);

    i->a = v;
    i->t = t;
    i->f = f;
}

static int gen_const(int ty, uint64_t v)
{
    struct ins *i = emit_dst(IR_CONST, ty);

    i->imm = ty == IT_I32 || ty == IT_F32 ? v & 0xffffffffu : v;
    return i->dst;
}

static int unop(int op, int ty, int a)
{
    struct ins *i = emit_dst(op, ty);

    i->a = a;
    return i->dst;
}

static int binop(int op, int ty, int a, int b)
{
    struct ins *i = emit_dst(op, ty);

    i->a = a;
    i->b = b;
    return i->dst;
}

static int compare(int op, int aty, int a, int b)
{
    struct ins *i = emit_dst(op, IT_I32);

    i->aty = (uint8_t)aty;
    i->a = a;
    i->b = b;
    return i->dst;
}

static int add_imm(int v, uint32_t off)
{
    int c;

    if (off == 0)
        return v;
    c = gen_const(IT_I32, off);
    return binop(IR_ADD, IT_I32, v, c);
}

static int log2_of(uint32_t a)
{
    int n = 0;

    while (n < 4 && !(a & 1)) {
        a >>= 1;
        n++;
    }
    return n;
}

static uint32_t low_bit(uint32_t v)
{
    return v & (0u - v);
}

/* ---- types ------------------------------------------------------------ */

static int is_aggr(struct type *t)              /* lives in memory */
{
    return is_record(t) || is_complex(t);
}

static int itype(struct type *t)
{
    t = int_kind(t);
    switch (t->kind) {
    case TY_VOID: return IT_VOID;
    case TY_LLONG: case TY_ULLONG: return IT_I64;
    case TY_FLOAT: return IT_F32;
    case TY_DOUBLE: case TY_LDOUBLE: return IT_F64;
    default: return IT_I32;             /* integers, pointers, addresses of records */
    }
}

static int mtype(struct type *t)
{
    t = int_kind(t);
    switch (t->kind) {
    case TY_BOOL: case TY_CHAR: case TY_UCHAR: return MT_U8;
    case TY_SCHAR: return MT_S8;
    case TY_SHORT: return MT_S16;
    case TY_USHORT: return MT_U16;
    case TY_LLONG: case TY_ULLONG: return MT_I64;
    case TY_FLOAT: return MT_F32;
    case TY_DOUBLE: case TY_LDOUBLE: return MT_F64;
    default: return MT_I32;
    }
}

/* ---- memory ----------------------------------------------------------- */

static struct addr slot_addr(int slot)
{
    struct ins *i = emit_dst(IR_SLOT, IT_I32);
    struct addr a;

    i->slot = slot;
    a.base = i->dst;
    a.off = 0;
    a.align = fn->slots[slot].align;
    a.is_volatile = 0;
    a.bf = NULL;
    return a;
}

static struct addr reg_addr(int v, uint32_t align)
{
    struct addr a;

    a.base = v;
    a.off = 0;
    a.align = align;
    a.is_volatile = 0;
    a.bf = NULL;
    return a;
}

static int load_mem(struct addr *a, uint32_t off, int mty)
{
    struct ins *i = emit_dst(IR_LOAD, mt_itype(mty));

    i->mty = (uint8_t)mty;
    i->a = a->base;
    i->imm = (a->off + off) & 0xffffffffu;
    i->align = (uint8_t)log2_of(off ? (low_bit(off) < a->align ? low_bit(off) : a->align) : a->align);
    if (a->is_volatile)
        i->flags |= INS_VOLATILE;
    return i->dst;
}

static void store_mem(struct addr *a, uint32_t off, int mty, int v)
{
    struct ins *i = emit(IR_STORE, IT_VOID);

    i->mty = (uint8_t)mty;
    i->a = a->base;
    i->b = v;
    i->imm = (a->off + off) & 0xffffffffu;
    i->align = (uint8_t)log2_of(off ? (low_bit(off) < a->align ? low_bit(off) : a->align) : a->align);
    if (a->is_volatile)
        i->flags |= INS_VOLATILE;
}

static void copy_mem(struct addr *dst, struct addr *src, uint32_t size)
{
    struct ins *i;
    int d, s;

    if (size == 0)
        return;
    d = add_imm(dst->base, dst->off);
    s = add_imm(src->base, src->off);
    i = emit(IR_MEMCPY, IT_VOID);
    i->a = d;
    i->b = s;
    i->imm = size;
    i->align = (uint8_t)log2_of(dst->align < src->align ? dst->align : src->align);
    if (dst->is_volatile || src->is_volatile)
        i->flags |= INS_VOLATILE;
}

static void zero_mem(struct addr *dst, uint32_t size)
{
    struct ins *i;
    int d;

    if (size == 0)
        return;
    d = add_imm(dst->base, dst->off);
    i = emit(IR_MEMZERO, IT_VOID);
    i->a = d;
    i->imm = size;
    i->align = (uint8_t)log2_of(dst->align);
}

static int addr_value(struct addr *a)
{
    return add_imm(a->base, a->off);
}

/* A slot for the rest of the current full expression. */
static int temp_slot(uint32_t size, uint32_t align, int mty)
{
    int i, s = -1;

    for (i = 0; i < fn->nslots; i++) {
        struct slot *p = &fn->slots[i];
        if (p->is_temp && !p->busy && p->size == size && p->align == align && p->mty == mty) {
            s = i;
            break;
        }
    }
    if (s < 0) {
        s = new_slot(fn, size, align, mty);
        fn->slots[s].is_temp = 1;
    }
    fn->slots[s].busy = 1;
    if (ntemps == captemps) {
        captemps = captemps ? captemps * 2 : 32;
        temps = xrealloc(temps, (size_t)captemps * sizeof *temps);
    }
    temps[ntemps++] = s;
    return s;
}

static int scalar_temp(int ity)
{
    static const uint8_t mt[] = {MT_NONE, MT_I32, MT_I64, MT_F32, MT_F64};
    uint32_t size = ity == IT_I64 || ity == IT_F64 ? 8 : 4;

    return temp_slot(size, size, mt[ity]);
}

static void release_temps(int mark)
{
    while (ntemps > mark)
        fn->slots[temps[--ntemps]].busy = 0;
}

static int temp_load(int slot)
{
    struct addr a = slot_addr(slot);

    return load_mem(&a, 0, fn->slots[slot].mty);
}

static void temp_store(int slot, int v)
{
    struct addr a = slot_addr(slot);

    store_mem(&a, 0, fn->slots[slot].mty, v);
}

/* ---- variables -------------------------------------------------------- */

static uint32_t sym_align(struct symbol *s)
{
    uint32_t a = type_align(s->type);

    return s->align > a ? s->align : a;
}

static int sym_slot(struct symbol *s)
{
    if (s->slot < 0) {
        struct slot *p;
        if (is_vla(s->type)) {
            s->by_ref = 1;
            s->slot = new_slot(fn, 4, 4, MT_I32);
        } else {
            int mty = is_scalar(s->type) ? mtype(s->type) : MT_NONE;
            uint32_t a = object_align(s->type);
            s->slot = new_slot(fn, type_size(s->type), s->align > a ? s->align : a, mty);
        }
        p = &fn->slots[s->slot];
        p->sym = s;
        p->is_volatile = (s->type->quals & Q_VOLATILE) != 0;
        if (p->align > 16)
            error_at(s->loc, "alignment of an automatic object above 16 is not supported");
    }
    return s->slot;
}

static struct addr var_addr(struct symbol *s)
{
    struct addr a;

    if (s->is_static_dur || s->kind == SYM_FUNC) {
        struct ins *i = emit_dst(IR_SYM, IT_I32);
        i->sym = s;
        a = reg_addr(i->dst, s->kind == SYM_FUNC ? 4 : sym_align(s));
        return a;
    }
    a = slot_addr(sym_slot(s));
    if (s->by_ref) {
        int p = load_mem(&a, 0, MT_I32);
        a = reg_addr(p, type_align(s->type));
    }
    return a;
}

/* ---- conversions ------------------------------------------------------ */

static int widen(int v, int uns)
{
    return unop(uns ? IR_ZEXT : IR_SEXT, IT_I64, v);
}

static int to_bool(int v, struct type *from)
{
    int it = itype(from), z;

    if (from->kind == TY_BOOL)
        return v;
    z = gen_const(it, 0);
    return compare(it == IT_F32 || it == IT_F64 ? IR_FNE : IR_NE, it, v, z);
}

static int narrow(int v, struct type *to)
{
    switch (int_kind(to)->kind) {
    case TY_CHAR: case TY_UCHAR: return unop(IR_ZEXT8, IT_I32, v);
    case TY_SCHAR: return unop(IR_SEXT8, IT_I32, v);
    case TY_SHORT: return unop(IR_SEXT16, IT_I32, v);
    case TY_USHORT: return unop(IR_ZEXT16, IT_I32, v);
    default: return v;
    }
}

static int convert(int v, struct type *from, struct type *to)
{
    int fi = itype(from), ti = itype(to), i;
    int ff = fi == IT_F32 || fi == IT_F64, tf = ti == IT_F32 || ti == IT_F64;

    from = int_kind(from);
    to = int_kind(to);
    if (from == to || to->kind == TY_VOID)
        return v;
    if (to->kind == TY_BOOL)
        return to_bool(v, from);
    if (ff && tf)
        return fi == ti ? v : unop(IR_FCONV, ti, v);
    if (ff) {
        struct ins *c;
        int wide = is_unsigned(to) && type_size(to) >= 4;
        c = emit_dst(wide ? IR_FTOU : IR_FTOS, ti);
        c->aty = (uint8_t)fi;
        c->a = v;
        return narrow(c->dst, to);
    }
    if (tf) {
        struct ins *c = emit_dst(is_unsigned(from) && type_size(from) >= 4 ? IR_UTOF : IR_STOF, ti);
        c->aty = (uint8_t)fi;
        c->a = v;
        return c->dst;
    }
    if (ti == IT_I64) {
        if (fi != IT_I64)
            v = widen(v, is_unsigned(from));
        if (to->prec && !(fi == IT_I64 && from->prec && from->prec <= to->prec
                          && is_unsigned(from) == is_unsigned(to))) {
            int c = gen_const(IT_I32, (uint64_t)(64 - to->prec));
            v = binop(IR_SHL, IT_I64, v, c);
            c = gen_const(IT_I32, (uint64_t)(64 - to->prec));
            v = binop(is_unsigned(to) ? IR_SHRU : IR_SHRS, IT_I64, v, c);
        }
        return v;
    }
    if (fi == IT_I64)
        return narrow(unop(IR_TRUNC, IT_I32, v), to);
    /* 32-bit registers hold narrow types already extended */
    i = (int)type_size(to);
    if (i >= 4 || (type_size(from) < type_size(to) && is_unsigned(from))
        || (type_size(from) < type_size(to) && !is_unsigned(to)))
        return v;
    return narrow(v, to);
}

/* ---- bit-fields ------------------------------------------------------- */

static int bf_mtype(struct member *m)
{
    return m->unit == 1 ? MT_U8 : m->unit == 2 ? MT_U16 : m->unit == 4 ? MT_I32 : MT_I64;
}

static int bf_itype(const struct member *m)
{
    return m->unit > 4 ? IT_I64 : IT_I32;
}

/* The bytes a bit-field lives in, as one unsigned value. Units of 3, 5, 6 and 7 bytes (the
 * end of a packed record) go in pieces: nothing outside the record is touched. */
static int bf_load(struct addr *a, struct member *m)
{
    int it = bf_itype(m), v = -1, p, c;
    uint32_t off = 0, n = m->unit, sz;

    if (!(n & (n - 1)))
        return load_mem(a, 0, bf_mtype(m));
    for (; n; n -= sz, off += sz) {
        sz = n >= 4 ? 4 : n >= 2 ? 2 : 1;
        p = load_mem(a, off, sz == 4 ? MT_I32 : sz == 2 ? MT_U16 : MT_U8);
        if (it == IT_I64)
            p = widen(p, 1);
        if (off) {
            c = gen_const(IT_I32, off * 8);
            p = binop(IR_SHL, it, p, c);
        }
        v = v < 0 ? p : binop(IR_OR, it, v, p);
    }
    return v;
}

static void bf_store(struct addr *a, struct member *m, int w)
{
    int it = bf_itype(m), p, c;
    uint32_t off = 0, n = m->unit, sz;

    if (!(n & (n - 1))) {
        store_mem(a, 0, bf_mtype(m), w);
        return;
    }
    for (; n; n -= sz, off += sz) {
        sz = n >= 4 ? 4 : n >= 2 ? 2 : 1;
        p = w;
        if (off) {
            c = gen_const(IT_I32, off * 8);
            p = binop(IR_SHRU, it, p, c);
        }
        if (it == IT_I64)
            p = unop(IR_TRUNC, IT_I32, p);
        store_mem(a, off, sz == 4 ? MT_I32 : sz == 2 ? MT_U16 : MT_U8, p);
    }
}

/* Extract the field from its unit value and convert to the declared type. */
static int bf_extract(int v, struct member *m, struct type *t)
{
    int it = bf_itype(m), bits = it == IT_I64 ? 64 : 32;
    int uns = is_unsigned(t), left = bits - m->bitoff - m->bitwidth;
    int c;

    if (left > 0 && !(uns && m->bitoff == 0 && left == bits - m->unit * 8)) {
        c = gen_const(IT_I32, (uint64_t)left);
        v = binop(IR_SHL, it, v, c);
    } else {
        left = 0;
    }
    if (left + m->bitoff > 0) {
        c = gen_const(IT_I32, (uint64_t)(left + m->bitoff));
        v = binop(uns ? IR_SHRU : IR_SHRS, it, v, c);
    }
    if (it == IT_I64 && itype(t) == IT_I32)
        v = unop(IR_TRUNC, IT_I32, v);
    else if (it == IT_I32 && itype(t) == IT_I64)
        v = widen(v, uns);
    return v;
}

static int load_value(struct addr *a, struct type *t)
{
    if (a->bf)
        return bf_extract(bf_load(a, a->bf), a->bf, t);
    return load_mem(a, 0, mtype(t));
}

/* Store v (of type t); returns the value the object then has. */
static int store_value(struct addr *a, struct type *t, int v, int want)
{
    struct member *m = a->bf;
    int it, w, old, c;
    uint64_t mask;

    if (!m) {
        store_mem(a, 0, mtype(t), v);
        return v;
    }
    it = bf_itype(m);
    mask = ~(uint64_t)0 >> (64 - m->bitwidth);
    w = v;
    if (it == IT_I64 && itype(t) == IT_I32)
        w = widen(w, 1);
    else if (it == IT_I32 && itype(t) == IT_I64)
        w = unop(IR_TRUNC, IT_I32, w);
    if (m->bitwidth == m->unit * 8) {
        bf_store(a, m, w);
    } else {
        c = gen_const(it, mask);
        w = binop(IR_AND, it, w, c);
        if (m->bitoff) {
            c = gen_const(IT_I32, m->bitoff);
            w = binop(IR_SHL, it, w, c);
        }
        old = bf_load(a, m);
        c = gen_const(it, ~(mask << m->bitoff));
        old = binop(IR_AND, it, old, c);
        w = binop(IR_OR, it, old, w);
        bf_store(a, m, w);
    }
    if (want && int_kind(t)->kind != TY_BOOL) {
        int bits = itype(t) == IT_I64 ? 64 : 32;
        if (m->bitwidth < bits) {
            c = gen_const(IT_I32, (uint64_t)(bits - m->bitwidth));
            v = binop(IR_SHL, itype(t), v, c);
            c = gen_const(IT_I32, (uint64_t)(bits - m->bitwidth));
            v = binop(is_unsigned(t) ? IR_SHRU : IR_SHRS, itype(t), v, c);
        }
    }
    return v;
}

/* ---- addresses -------------------------------------------------------- */

/* Address held by pointer expression n, with constant offsets folded. */
static struct addr gen_ptr(struct node *n)
{
    struct addr a;

    switch (n->op) {
    case N_ADDR:
        if (n->a->op == N_MEMBER || n->a->op == N_VAR || n->a->op == N_DEREF
            || n->a->op == N_COMPLIT) {
            a = gen_addr(n->a);
            a.is_volatile = 0;
            return a;
        }
        break;
    case N_ADD: case N_SUB:
        if (n->b->op == N_NUM && n->a->type->kind == TY_PTR) {
            a = gen_ptr(n->a);
            a.off += n->op == N_ADD ? (uint32_t)n->b->val : 0u - (uint32_t)n->b->val;
            return a;
        }
        break;
    case N_CAST:
        if (n->type->kind == TY_PTR && n->a->type->kind == TY_PTR && !n->a->lval)
            return gen_ptr(n->a);
        break;
    default:
        break;
    }
    return reg_addr(gen_expr(n), 1);
}

static uint32_t object_known(struct node *n);

/* What is known about the alignment of the object p points into when p is made from the
 * name of an array: a packed member stays one when it is indexed. 0: only the type. */
static uint32_t pointee_align(struct node *p)
{
    uint32_t a, step;

    if (p->op == N_ADDR)
        return object_known(p->a);
    if (p->op == N_CAST && p->type->kind == TY_PTR && p->a->type->kind == TY_PTR
        && p->a->type->base->kind == TY_ARRAY && p->a->type->base->base == p->type->base)
        return pointee_align(p->a);     /* array to pointer */
    if ((p->op != N_ADD && p->op != N_SUB) || p->a->type->kind != TY_PTR || (a = pointee_align(p->a)) == 0)
        return 0;
    step = p->b->op == N_NUM ? low_bit((uint32_t)p->b->val) : type_align(p->type->base);
    return step && step < a ? step : a;
}

static uint32_t object_known(struct node *n)
{
    uint32_t a, b;

    if (n->op == N_DEREF) {
        a = type_align(n->type);
        b = pointee_align(n->a);
        return b && b < a ? b : a;
    }
    if (n->op == N_MEMBER) {
        a = object_known(n->a);
        b = low_bit(n->v.off);
        return b && b < a ? b : a;
    }
    return n->type->kind == TY_FUNC ? 4 : type_align(n->type);
}

static struct addr gen_addr(struct node *n)
{
    struct addr a;

    switch (n->op) {
    case N_VAR:
        a = var_addr(n->u.sym);
        break;
    case N_DEREF:
        a = gen_ptr(n->a);
        a.align = object_known(n);
        break;
    case N_MEMBER:
        a = gen_addr(n->a);
        a.off += n->v.off;
        if (n->v.off && low_bit(n->v.off) < a.align)
            a.align = low_bit(n->v.off);
        if (n->is_bf)
            a.bf = n->u.mem;
        break;
    case N_COMPLIT:
        a = slot_addr(sym_slot(n->u.sym));
        gen_init(&a, n->type, n->v.init);
        break;
    case N_CPLX: {
        uint32_t size = type_size(n->type) / 2;
        int re = gen_expr(n->a), im = gen_expr(n->b);
        a = slot_addr(temp_slot(2 * size, type_align(n->type), MT_NONE));
        store_mem(&a, 0, mtype(n->a->type), re);
        store_mem(&a, size, mtype(n->a->type), im);
        break;
    }
    default:                            /* a record value: its address */
        a = reg_addr(gen_expr(n), n->type->kind == TY_FUNC ? 4 : type_align(n->type));
        break;
    }
    a.is_volatile = (n->type->quals & Q_VOLATILE) != 0;
    return a;
}

/* ---- calls ------------------------------------------------------------ */

/* How a record travels: number of IR values, 0 if empty, -1 by reference. */
static int record_parts(struct type *t, int *it)
{
    uint32_t size = type_size(t);

    if (size == 0)
        return 0;
    if (size > 8)
        return -1;
    *it = size > 4 && type_align(t) >= 8 ? IT_I64 : IT_I32;
    return size > 4 && *it == IT_I32 ? 2 : 1;
}

/* A word-aligned copy of a small record, so that whole words can be read. */
static struct addr small_record(struct addr src, struct type *t)
{
    uint32_t size = type_size(t), n = size > 4 ? 8 : 4;
    struct addr a;

    if (size == n && src.align >= 4 && !src.is_volatile)
        return src;
    a = slot_addr(temp_slot(n, n, MT_NONE));
    copy_mem(&a, &src, size);
    return a;
}

struct arglist {
    int n, cap;
    int *v;
    uint8_t *ty;
};

static void push_arg(struct arglist *l, int v)
{
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 8;
        int *nv = NEWN(&fnmem, int, cap);
        uint8_t *nt = NEWN(&fnmem, uint8_t, cap);
        if (l->n) {
            memcpy(nv, l->v, (size_t)l->n * sizeof *nv);
            memcpy(nt, l->ty, (size_t)l->n);
        }
        l->v = nv;
        l->ty = nt;
        l->cap = cap;
    }
    l->v[l->n] = v;
    l->ty[l->n++] = fn->vtypes[v];
}

static void push_record(struct arglist *l, struct node *e)
{
    int it = IT_I32, parts = record_parts(e->type, &it), k;
    struct addr a = gen_addr(e);

    if (parts < 0) {
        struct addr t = slot_addr(temp_slot(type_size(e->type), type_align(e->type), MT_NONE));
        copy_mem(&t, &a, type_size(e->type));
        push_arg(l, t.base);
    } else if (parts > 0) {
        a = small_record(a, e->type);
        for (k = 0; k < parts; k++)
            push_arg(l, load_mem(&a, (uint32_t)k * 4, it == IT_I64 ? MT_I64 : MT_I32));
    }
}

static int gen_call(struct node *n)
{
    struct type *ft = n->a->type->base, *rt = n->type;
    struct arglist l;
    struct ir_call *c;
    struct ins *i;
    struct arg *a;
    struct symbol *callee = NULL;
    int target = -1, ret_slot = -1, rit = itype(rt), parts = 0, nfixed, k;
    struct param *p;

    memset(&l, 0, sizeof l);
    if (n->a->op == N_ADDR && n->a->a->op == N_VAR && n->a->a->u.sym->kind == SYM_FUNC)
        callee = n->a->a->u.sym;
    else
        target = gen_expr(n->a);
    if (is_aggr(rt)) {
        uint32_t size = type_size(rt);
        parts = record_parts(rt, &rit);
        if (parts < 0) {
            ret_slot = temp_slot(size, type_align(rt), MT_NONE);
            push_arg(&l, slot_addr(ret_slot).base);
            rit = IT_VOID;
        } else if (parts == 0) {
            ret_slot = temp_slot(4, 4, MT_NONE);
            rit = IT_VOID;
        } else {
            size = size > 4 ? 8 : 4;
            ret_slot = temp_slot(size, size, MT_NONE);
            rit = size == 8 ? IT_I64 : IT_I32;
        }
    }
    p = ft->oldstyle ? NULL : ft->params;
    nfixed = -1;
    for (a = n->u.args; a; a = a->next) {
        if (!p && nfixed < 0)
            nfixed = l.n;
        if (p)
            p = p->next;
        if (is_aggr(a->e->type))
            push_record(&l, a->e);
        else
            push_arg(&l, gen_expr(a->e));
    }
    if (nfixed < 0 || !ft->variadic)
        nfixed = l.n;
    c = NEW(&perm, struct ir_call);
    c->nargs = l.n;
    c->nfixed = nfixed;
    c->variadic = ft->variadic;
    c->args = NEWN(&perm, int, l.n + 1);
    c->types = NEWN(&perm, uint8_t, l.n + 1);
    for (k = 0; k < l.n; k++) {
        c->args[k] = l.v[k];
        c->types[k] = l.ty[k];
    }
    i = emit(IR_CALL, rit);
    i->sym = callee;
    i->a = target;
    i->x.call = c;
    if (callee && callee->name
        && (strcmp(callee->name->text, "setjmp") == 0 || strcmp(callee->name->text, "_setjmp") == 0))
        fn->calls_setjmp = 1;
    if (rit != IT_VOID)
        i->dst = new_vreg(fn, rit);
    if (ret_slot >= 0) {
        struct addr r = slot_addr(ret_slot);
        if (parts > 0)
            store_mem(&r, 0, rit == IT_I64 ? MT_I64 : MT_I32, i->dst);
        return r.base;
    }
    return i->dst;
}

static int gen_va_arg(struct node *n)
{
    struct type *t = n->type;
    struct addr ap = gen_addr(n->a);
    int p = load_mem(&ap, 0, MT_I32), it, parts = 1, next;
    uint32_t size = 4;
    struct addr v;

    if (is_aggr(t)) {
        parts = record_parts(t, &it);
        if (parts == 0)
            return p;
        if (parts > 0 && type_size(t) > 4)
            size = 8;
    } else if (type_size(t) > 4) {
        size = 8;
    }
    if (parts > 0 && size == 8 && type_align(t) >= 8) {
        int c = gen_const(IT_I32, 7);
        p = binop(IR_ADD, IT_I32, p, c);
        c = gen_const(IT_I32, 0xfffffff8u);
        p = binop(IR_AND, IT_I32, p, c);
    }
    next = add_imm(p, size);
    store_mem(&ap, 0, MT_I32, next);
    v = reg_addr(p, 4);
    if (parts < 0)
        return load_mem(&v, 0, MT_I32);
    if (is_aggr(t))
        return p;
    v.align = size;
    return load_mem(&v, 0, mtype(t));
}

/* ---- expressions ------------------------------------------------------ */

static int arith_op(int op, struct type *t)
{
    int f = is_float(t), u = t->kind == TY_PTR || is_unsigned(t);

    switch (op) {
    case N_ADD: return f ? IR_FADD : IR_ADD;
    case N_SUB: return f ? IR_FSUB : IR_SUB;
    case N_MUL: return f ? IR_FMUL : IR_MUL;
    case N_DIV: return f ? IR_FDIV : u ? IR_DIVU : IR_DIVS;
    case N_MOD: return u ? IR_REMU : IR_REMS;
    case N_AND: return IR_AND;
    case N_OR: return IR_OR;
    case N_XOR: return IR_XOR;
    case N_SHL: return IR_SHL;
    default: return u ? IR_SHRU : IR_SHRS;
    }
}

static int gen_compare(struct node *n)
{
    struct type *t = n->a->type;
    int a = gen_expr(n->a), b = gen_expr(n->b), it = itype(t), x;
    int u = t->kind == TY_PTR || is_unsigned(t);

    if (is_float(t)) {
        switch (n->op) {
        case N_EQ: x = IR_FEQ; break;
        case N_NE: x = IR_FNE; break;
        case N_LT: x = IR_FLT; break;
        case N_LE: x = IR_FLE; break;
        case N_GT: x = IR_FGT; break;
        default: x = IR_FGE; break;
        }
        return compare(x, it, a, b);
    }
    switch (n->op) {
    case N_EQ: return compare(IR_EQ, it, a, b);
    case N_NE: return compare(IR_NE, it, a, b);
    case N_LT: return compare(u ? IR_LTU : IR_LTS, it, a, b);
    case N_LE: return compare(u ? IR_LEU : IR_LES, it, a, b);
    case N_GT: return compare(u ? IR_LTU : IR_LTS, it, b, a);
    default: return compare(u ? IR_LEU : IR_LES, it, b, a);
    }
}

static void gen_cond1(struct node *n, struct block *t, struct block *f);

static void gen_cond(struct node *n, struct block *t, struct block *f)
{
    nest_in(n->loc);
    gen_cond1(n, t, f);
    nest_out();
}

static void gen_cond1(struct node *n, struct block *t, struct block *f)
{
    struct block *mid;

    switch (n->op) {
    case N_NUM:
        jump_to(const_nonzero(n) ? t : f);
        break;
    case N_LNOT:
        gen_cond(n->a, f, t);
        return;
    case N_LAND: case N_LOR:
        mid = new_block(fn);
        if (n->op == N_LAND)
            gen_cond(n->a, mid, f);
        else
            gen_cond(n->a, t, mid);
        start_block(mid);
        gen_cond(n->b, t, f);
        return;
    default: {
        int v = gen_expr(n);
        if (itype(n->type) != IT_I32)
            v = to_bool(v, n->type);
        branch(v, t, f);
        break;
    }
    }
}

static int gen_logical(struct node *n)
{
    struct block *t = new_block(fn), *f = new_block(fn), *end = new_block(fn);
    int s = scalar_temp(IT_I32);

    gen_cond(n, t, f);
    start_block(t);
    temp_store(s, gen_const(IT_I32, 1));
    jump_to(end);
    start_block(f);
    temp_store(s, gen_const(IT_I32, 0));
    jump_to(end);
    start_block(end);
    return temp_load(s);
}

static int gen_conditional(struct node *n)
{
    struct block *t = new_block(fn), *f = new_block(fn), *end = new_block(fn);
    int s = -1, v, it = itype(n->type);

    if (it != IT_VOID)
        s = scalar_temp(it);
    if (n->op == N_ELVIS) {
        /* the condition's value is also the result */
        v = gen_expr(n->a);
        temp_store(s, convert(v, n->a->type, n->type));
        if (itype(n->a->type) != IT_I32)
            v = to_bool(v, n->a->type);
        branch(v, end, f);
        start_block(f);
        temp_store(s, gen_expr(n->b));
    } else {
        gen_cond(n->a, t, f);
        start_block(t);
        v = gen_expr(n->b);
        if (s >= 0)
            temp_store(s, v);
        jump_to(end);
        start_block(f);
        v = gen_expr(n->c);
        if (s >= 0)
            temp_store(s, v);
    }
    jump_to(end);
    start_block(end);
    return s >= 0 ? temp_load(s) : -1;
}

static int gen_assign(struct node *n)
{
    struct addr a, b;
    int v;

    if (is_aggr(n->type)) {
        b = gen_addr(n->b);
        a = gen_addr(n->a);
        copy_mem(&a, &b, type_size(n->type));
        return addr_value(&a);
    }
    v = gen_expr(n->b);
    a = gen_addr(n->a);
    return store_value(&a, n->type, v, 1);
}

static int gen_assignop(struct node *n)
{
    struct addr a = gen_addr(n->a);
    int b = gen_expr(n->b), old, v;

    old = load_value(&a, n->type);
    v = convert(old, n->type, n->optype);
    v = binop(arith_op((int)n->val, n->optype), itype(n->optype), v, b);
    v = convert(v, n->optype, n->type);
    v = store_value(&a, n->type, v, n->op == N_ASSIGNOP);
    return n->op == N_POSTOP ? old : v;
}

static int gen_stmt_expr(struct node *n)
{
    struct stmt *s;
    int save_sp = sp_slot, v = -1;

    for (s = n->v.stmt->s; s; s = s->next) {
        if (!s->next && s->kind == S_EXPR)
            v = gen_expr(s->e);         /* its temporaries outlive the block */
        else
            gen_stmt(s);
    }
    sp_slot = save_sp;                  /* arrays stay allocated until the function ends */
    return v;
}

static int gen_builtin(struct node *n)
{
    struct ins *i;

    switch (n->val) {
    case B_TRAP:
        terminate(emit(IR_TRAP, IT_VOID));
        return -1;
    default:
        i = emit_dst(IR_FRAMEADDR, IT_I32);
        i->imm = n->val == B_RETURN_ADDRESS;
        return i->dst;
    }
}

/* Returns the value; for records, the address of the value. */
static int gen_expr(struct node *n)
{
    struct addr a;
    int v, w;
    loc_t save = cur_loc;

    cur_loc = n->loc;
    nest_in(cur_loc);
    switch (n->op) {
    case N_NUM:
        v = gen_const(itype(n->type), n->val);
        break;
    case N_VAR: case N_DEREF: case N_MEMBER: case N_COMPLIT: case N_CPLX:
        a = gen_addr(n);
        if (is_aggr(n->type) || n->type->kind == TY_ARRAY || n->type->kind == TY_FUNC)
            v = addr_value(&a);
        else if (n->type->kind == TY_VOID)
            v = -1;
        else
            v = load_value(&a, n->type);
        break;
    case N_ADDR:
        a = gen_addr(n->a);
        v = addr_value(&a);
        break;
    case N_CAST:
        v = gen_expr(n->a);
        if (n->type->kind == TY_VOID)
            v = -1;
        else if (!is_aggr(n->type))
            v = convert(v, n->a->type, n->type);
        break;
    case N_NEG:
        v = gen_expr(n->a);
        v = unop(is_float(n->type) ? IR_FNEG : IR_NEG, itype(n->type), v);
        break;
    case N_BITNOT:
        v = gen_expr(n->a);
        v = unop(IR_NOT, itype(n->type), v);
        break;
    case N_LNOT:
        v = gen_expr(n->a);
        w = gen_const(itype(n->a->type), 0);
        v = compare(is_float(n->a->type) ? IR_FEQ : IR_EQ, itype(n->a->type), v, w);
        break;
    case N_ADD: case N_SUB:
        if (n->type->kind == TY_PTR && n->b->op == N_NUM) {
            a = gen_ptr(n);
            v = addr_value(&a);
            break;
        }
        /* fall through */
    case N_MUL: case N_DIV: case N_MOD: case N_AND: case N_OR: case N_XOR: case N_SHL: case N_SHR:
        v = gen_expr(n->a);
        w = gen_expr(n->b);
        v = binop(arith_op(n->op, n->type), itype(n->type), v, w);
        break;
    case N_EQ: case N_NE: case N_LT: case N_LE: case N_GT: case N_GE:
        v = gen_compare(n);
        break;
    case N_LAND: case N_LOR:
        v = gen_logical(n);
        break;
    case N_COND: case N_ELVIS:
        v = gen_conditional(n);
        break;
    case N_COMMA:
        gen_expr(n->a);
        v = gen_expr(n->b);
        break;
    case N_ASSIGN:
        v = gen_assign(n);
        break;
    case N_ASSIGNOP: case N_POSTOP:
        v = gen_assignop(n);
        break;
    case N_CALL:
        v = gen_call(n);
        break;
    case N_STMTEXPR:
        v = gen_stmt_expr(n);
        break;
    case N_VA_START:
        v = emit_dst(IR_VASTART, IT_I32)->dst;
        a = gen_addr(n->a);
        store_mem(&a, 0, MT_I32, v);
        v = -1;
        break;
    case N_VA_ARG:
        v = gen_va_arg(n);
        break;
    case N_ALLOCA:
        v = gen_expr(n->a);
        v = unop(IR_ALLOCA, IT_I32, v);
        fn->has_alloca = 1;
        if (has_vla)                    /* the level that blocks, labels and jumps go back to keeps this */
            temp_store(sp_slot, emit_dst(IR_STACKSAVE, IT_I32)->dst);
        break;
    case N_BUILTIN:
        v = gen_builtin(n);
        break;
    default:
        ice("unexpected expression node");
        v = -1;
        break;
    }
    nest_out();
    cur_loc = save;
    return v;
}

/* ---- initialisation --------------------------------------------------- */

static int item_is_zero(struct inititem *i)
{
    return i->e->op == N_NUM && i->e->val == 0;
}

static void gen_init(struct addr *obj, struct type *t, struct inititem *items)
{
    uint32_t size = type_size(t), covered = 0, end = 0;
    int count = 0, nonzero = 0, ordered = 1, zeroed = 0;
    struct inititem *i;

    for (i = items; i; i = i->next) {
        count++;
        if (!item_is_zero(i))
            nonzero++;
        if (i->off < end)
            ordered = 0;
        if (!i->bf)
            covered += type_size(i->type);
        end = i->off + type_size(i->type);
    }
    if (!is_scalar(t) && (!ordered || covered < size)) {
        zeroed = 1;
        if (!(nonzero >= 5 && size <= (uint32_t)count * 32 && items_static(items)))
            zero_mem(obj, size);
    }
    if (nonzero >= 5 && size <= (uint32_t)count * 32 && items_static(items)) {
        struct symbol *s = anon_static(t, ".LCI");      /* copy a ready-made image */
        struct addr src;
        s->is_string = 1;
        s->init = static_data(items, size);
        src = var_addr(s);
        copy_mem(obj, &src, size);
        return;
    }
    for (i = items; i; i = i->next) {
        struct addr a = *obj;
        a.off += i->off;
        if (i->off && low_bit(i->off) < a.align)
            a.align = low_bit(i->off);
        a.bf = i->bf;
        cur_loc = i->e->loc;
        if (i->type->kind == TY_ARRAY || is_aggr(i->type)) {
            struct addr b = gen_addr(i->e);
            copy_mem(&a, &b, type_size(i->type));
        } else if (!(zeroed && ordered && item_is_zero(i))) {
            store_value(&a, i->type, gen_expr(i->e), 0);
        }
    }
}

/* ---- statements ------------------------------------------------------- */

static void restore_sp(int slot)
{
    if (has_vla && slot >= 0) {
        struct ins *i;
        int v = temp_load(slot);
        i = emit(IR_STACKRESTORE, IT_VOID);
        i->a = v;
    }
}

static int save_sp(void)
{
    int s = new_slot(fn, 4, 4, MT_I32);
    struct ins *i = emit_dst(IR_STACKSAVE, IT_I32);

    temp_store(s, i->dst);
    return s;
}

static void gen_full_expr(struct node *e)
{
    int mark = ntemps;

    gen_expr(e);
    release_temps(mark);
}

static void gen_full_cond(struct node *e, struct block *t, struct block *f)
{
    int mark = ntemps;

    gen_cond(e, t, f);
    release_temps(mark);
}

static struct block *label_block(struct label *l)
{
    if (!l->blk)
        l->blk = new_block(fn);
    return l->blk;
}

static void gen_loop(struct stmt *s)
{
    struct block *body = new_block(fn), *cont = new_block(fn), *test = cont,
                 *exit = new_block(fn);
    struct block *sbrk = jump.brk, *scont = jump.cont;
    int sbsp = jump.brk_sp, scsp = jump.cont_sp;

    if (s->kind == S_FOR && s->e2)
        test = new_block(fn);
    if (s->kind != S_DO)
        jump_to(test);
    else
        jump_to(body);
    jump.brk = exit;
    jump.cont = cont;
    jump.brk_sp = jump.cont_sp = sp_slot;
    cur_depth++;
    start_block(body);
    gen_stmt(s->s);
    jump_to(cont);
    start_block(cont);
    if (test != cont) {
        gen_full_expr(s->e2);
        jump_to(test);
        start_block(test);
    }
    if (s->e)
        gen_full_cond(s->e, body, exit);
    else
        jump_to(body);
    cur_depth--;
    start_block(exit);
    jump.brk = sbrk;
    jump.cont = scont;
    jump.brk_sp = sbsp;
    jump.cont_sp = scsp;
}

static int case_cmp(const struct ir_case *a, const struct ir_case *b)
{
    return a->val < b->val ? -1 : a->val > b->val;
}

static void sort_cases(struct ir_case *c, int n)        /* heap sort: no recursion, no libc */
{
    int start = n / 2, end = n, root, child;
    struct ir_case t;

    while (end > 1) {
        if (start > 0) {
            start--;
        } else {
            end--;
            t = c[end];
            c[end] = c[0];
            c[0] = t;
        }
        for (root = start; (child = 2 * root + 1) < end; root = child) {
            if (child + 1 < end && case_cmp(&c[child], &c[child + 1]) < 0)
                child++;
            if (case_cmp(&c[root], &c[child]) >= 0)
                break;
            t = c[root];
            c[root] = c[child];
            c[child] = t;
        }
    }
}

static void gen_switch(struct stmt *s)
{
    struct block *exit = new_block(fn), *def = exit, *sbrk = jump.brk;
    int sbsp = jump.brk_sp, mark = ntemps, v, n = 0, it = itype(s->type), wide;
    int uns = is_unsigned(s->type);
    struct stmt *c;
    struct ir_switch *sw;
    struct ins *i;

    v = gen_expr(s->e);
    release_temps(mark);
    wide = it == IT_I64;
    for (c = s->cases; c; c = c->case_next) {
        c->blk = new_block(fn);
        if (c->is_default)
            def = c->blk;
        else if (!wide && c->hi - c->lo < 64)
            n += (int)(c->hi - c->lo) + 1;
    }
    for (c = s->cases; c; c = c->case_next) {   /* long ranges and 64-bit values */
        struct block *next;
        int x, k;
        if (c->is_default || (!wide && c->hi - c->lo < 64))
            continue;
        if (uns ? c->hi < c->lo : (c->hi ^ (uint64_t)1 << 63) < (c->lo ^ (uint64_t)1 << 63))
            continue;                           /* empty */
        next = new_block(fn);
        k = gen_const(it, c->lo);
        if (c->hi == c->lo) {
            x = compare(IR_EQ, it, v, k);
        } else {
            x = binop(IR_SUB, it, v, k);
            k = gen_const(it, c->hi - c->lo);
            x = compare(IR_LEU, it, x, k);
        }
        branch(x, c->blk, next);
        start_block(next);
    }
    if (n > 0) {
        sw = NEW(&perm, struct ir_switch);
        sw->cases = NEWN(&perm, struct ir_case, n);
        for (c = s->cases; c; c = c->case_next) {
            uint64_t k;
            if (c->is_default || wide || c->hi - c->lo >= 64)
                continue;
            for (k = 0; k <= c->hi - c->lo; k++) {
                sw->cases[sw->n].val = (uint32_t)((c->lo + k) & 0xffffffffu);
                sw->cases[sw->n++].blk = c->blk;
            }
        }
        sort_cases(sw->cases, sw->n);
        i = emit(IR_SWITCH, IT_VOID);
        i->a = v;
        i->t = def;
        i->x.sw = sw;
    } else {
        jump_to(def);
    }
    start_block(new_block(fn));         /* statements before the first case */
    jump.brk = exit;
    jump.brk_sp = sp_slot;
    gen_stmt(s->s);
    jump_to(exit);
    start_block(exit);
    jump.brk = sbrk;
    jump.brk_sp = sbsp;
}

static void gen_return(struct stmt *s)
{
    int v = -1, it = IT_VOID, mark = ntemps;
    struct ins *i;

    if (s->e) {
        if (is_aggr(ret_ctype)) {
            struct addr a = gen_addr(s->e);
            int parts = record_parts(ret_ctype, &it);
            if (parts < 0) {
                struct addr d = reg_addr(temp_load(sret_slot), type_align(ret_ctype));
                copy_mem(&d, &a, type_size(ret_ctype));
                it = IT_VOID;
            } else if (parts > 0) {
                a = small_record(a, ret_ctype);
                it = type_size(ret_ctype) > 4 ? IT_I64 : IT_I32;
                /* 8 bytes aligned to 4: the back end splits the load into words */
                v = load_mem(&a, 0, it == IT_I64 ? MT_I64 : MT_I32);
            }
        } else {
            v = gen_expr(s->e);
            it = itype(ret_ctype);
        }
    }
    release_temps(mark);
    i = emit(IR_RET, IT_VOID);
    i->a = v;
    i->ty = (uint8_t)IT_VOID;
    i->aty = (uint8_t)(v >= 0 ? it : IT_VOID);
    terminate(i);
}

static void gen_vla(struct stmt *s)
{
    struct addr a;
    int mark = ntemps, v;

    if (s->e) {                         /* the size of a type */
        v = gen_expr(s->e);
        a = slot_addr(sym_slot(s->sym));
        store_mem(&a, 0, MT_I32, v);
    } else {                            /* the array itself */
        struct node *size = mk_sizeof(s->sym->type, s->loc);
        int slot = sym_slot(s->sym);
        v = gen_expr(size);
        v = unop(IR_ALLOCA, IT_I32, v);
        fn->has_alloca = 1;
        a = slot_addr(slot);
        store_mem(&a, 0, MT_I32, v);
        sp_slot = save_sp();
    }
    release_temps(mark);
}

static void gen_stmt(struct stmt *s)
{
    cur_loc = s->loc;
    switch (s->kind) {
    case S_EXPR:
        gen_full_expr(s->e);
        break;
    case S_INIT:
        if (s->init) {
            struct addr a;
            int mark = ntemps, slot = sym_slot(s->sym);
            a = slot_addr(slot);
            a.is_volatile = (s->sym->type->quals & Q_VOLATILE) != 0;
            gen_init(&a, s->sym->type, s->init);
            release_temps(mark);
        } else if (s->sym->type->kind == TY_ARRAY || is_aggr(s->sym->type)) {
            sym_slot(s->sym);
        }
        break;
    case S_BLOCK: {
        struct stmt *b;
        int save = sp_slot;
        for (b = s->s; b; b = b->next)
            gen_stmt(b);
        if (sp_slot != save) {
            restore_sp(save);
            sp_slot = save;
        }
        break;
    }
    case S_IF: {
        struct block *t = new_block(fn), *e = new_block(fn), *end = s->s2 ? new_block(fn) : e;
        gen_full_cond(s->e, t, e);
        start_block(t);
        gen_stmt(s->s);
        jump_to(end);
        if (s->s2) {
            start_block(e);
            gen_stmt(s->s2);
            jump_to(end);
        }
        start_block(end);
        break;
    }
    case S_WHILE: case S_DO: case S_FOR:
        gen_loop(s);
        break;
    case S_SWITCH:
        gen_switch(s);
        break;
    case S_CASE:
        if (s->blk) {
            jump_to(s->blk);
            start_block(s->blk);
        }
        break;
    case S_LABEL: {
        struct block *b = label_block(s->label);
        jump_to(b);
        start_block(b);
        restore_sp(sp_slot);
        break;
    }
    case S_GOTO:
        jump_to(label_block(s->label));
        start_block(new_block(fn));
        break;
    case S_BREAK:
        if (jump.brk_sp != sp_slot)
            restore_sp(jump.brk_sp);
        jump_to(jump.brk);
        start_block(new_block(fn));
        break;
    case S_CONTINUE:
        if (jump.cont_sp != sp_slot)
            restore_sp(jump.cont_sp);
        jump_to(jump.cont);
        start_block(new_block(fn));
        break;
    case S_RETURN:
        gen_return(s);
        break;
    case S_VLA:
        gen_vla(s);
        break;
    default:
        break;
    }
}

/* ---- functions -------------------------------------------------------- */

static int add_param(int ty)
{
    struct ins *i = emit_dst(IR_PARAM, ty);
    uint8_t *p = NEWN(&perm, uint8_t, fn->nparams + 1);

    if (fn->nparams)
        memcpy(p, fn->ptypes, (size_t)fn->nparams);
    p[fn->nparams] = (uint8_t)ty;
    fn->ptypes = p;
    i->imm = (uint64_t)fn->nparams++;
    return i->dst;
}

static void gen_param(struct param *p, int oldstyle)
{
    struct type *t = p->type;
    struct symbol *s = p->sym;
    struct addr a;
    int v, it = IT_I32, parts, k, vals[2];

    s->slot = -1;
    if (is_aggr(t)) {
        parts = record_parts(t, &it);
        if (parts < 0) {
            v = add_param(IT_I32);
            s->by_ref = 1;
            s->slot = new_slot(fn, 4, 4, MT_I32);
            fn->slots[s->slot].sym = s;
            temp_store(s->slot, v);
            return;
        }
        for (k = 0; k < parts; k++)
            vals[k] = add_param(it);
        s->slot = new_slot(fn, type_size(t) > 4 ? 8 : 4, sym_align(s) > 4 ? sym_align(s) : 4, MT_NONE);
        fn->slots[s->slot].sym = s;
        a = slot_addr(s->slot);
        for (k = 0; k < parts; k++)
            store_mem(&a, (uint32_t)k * 4, it == IT_I64 ? MT_I64 : MT_I32, vals[k]);
        return;
    }
    if (oldstyle && t->kind == TY_FLOAT) {
        v = add_param(IT_F64);
        v = unop(IR_FCONV, IT_F32, v);
    } else {
        v = add_param(itype(t));
        /* The caller extends narrow arguments to the declared type (not known to
         * be the case for definitions without a prototype); mem2reg and the
         * value pass rely on this mark. */
        if (!oldstyle && mtype(t) >= MT_S8 && mtype(t) <= MT_U16)
            cur->last->mty = (uint8_t)mtype(t);
    }
    a = slot_addr(sym_slot(s));
    store_mem(&a, 0, mtype(t), v);
}

/* Remove the empty blocks and jumps to jumps that structured code leaves. */
static void tidy(struct ir_func *f)
{
    struct block *b;

    for (b = f->blocks; b; b = b->next) {
        int i, n = ir_nsuccs(b->last);
        for (i = 0; i < n; i++) {
            struct block *s = ir_succ(b->last, i), *t = s;
            int limit = 8;
            while (t->first == t->last && t->last->op == IR_JMP && limit-- > 0)
                t = t->last->t;
            if (t == s)
                continue;
            if (b->last->op == IR_SWITCH && i > 0)
                b->last->x.sw->cases[i - 1].blk = t;
            else if (i == 0)
                b->last->t = t;
            else
                b->last->f = t;
        }
        if (b->last->op == IR_BR && b->last->t == b->last->f) {
            b->last->op = IR_JMP;
            b->last->a = -1;
            b->last->f = NULL;
        }
    }
}

struct ir_func *irgen(struct symbol *sym, struct stmt *body, struct param *params, int vla)
{
    struct type *ft = sym->type;
    struct param *p;
    struct ins *i;
    struct block *b;
    int it = IT_VOID, parts;

    fn = NEW(&perm, struct ir_func);
    fn->sym = sym;
    fn->variadic = ft->variadic;
    cur_loc = sym->loc;
    cur_depth = 0;
    ntemps = 0;
    has_vla = vla;
    sp_slot = -1;
    sret_slot = -1;
    ret_ctype = unqual(ft->base);
    memset(&jump, 0, sizeof jump);
    jump.brk_sp = jump.cont_sp = -1;
    start_block(new_block(fn));

    fn->ret_type = itype(ret_ctype);
    if (is_aggr(ret_ctype)) {
        parts = record_parts(ret_ctype, &it);
        fn->ret_type = parts <= 0 ? IT_VOID : type_size(ret_ctype) > 4 ? IT_I64 : IT_I32;
        if (parts < 0) {
            int v = add_param(IT_I32);
            sret_slot = new_slot(fn, 4, 4, MT_I32);
            temp_store(sret_slot, v);
        }
    }
    for (p = params; p; p = p->next)
        gen_param(p, ft->oldstyle);
    if (has_vla)
        sp_slot = save_sp();
    gen_stmt(body);

    i = emit(IR_RET, IT_VOID);          /* falling off the end */
    if (strcmp(sym->asmname, "main") == 0 && fn->ret_type == IT_I32) {
        ir_remove(cur, i);
        parts = gen_const(IT_I32, 0);
        i->a = parts;
        i->aty = IT_I32;
        ir_append(cur, i);
    }
    for (b = fn->blocks; b; b = b->next)
        if (!b->last || b->last->op < IR_TERMINATORS) {
            i = new_ins(&perm, IR_TRAP);        /* never reached */
            ir_append(b, i);
        }
    for (b = fn->blocks; b; b = b->next) {      /* a jump ends the block */
        struct ins *t = b->first;
        while (t->op < IR_TERMINATORS)
            t = t->next;
        t->next = NULL;
        b->last = t;
    }
    tidy(fn);
    ir_cfg(fn, &perm);
    return fn;
}
