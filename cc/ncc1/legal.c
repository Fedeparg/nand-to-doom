/* Legalisation: rewrite the IR so that every vreg fits one 32-bit register.
 *  - i64 and f64 vregs become pairs: the low word keeps the number, hi[] has the
 *    high word; f32 vregs are retyped to i32;
 *  - soft-float and the long 64-bit operations become calls to the runtime;
 *  - calls and parameters get their argument words (abi_assign);
 *  - misaligned accesses, small copies and switches are expanded.
 * SSA form is kept: a wide phi becomes two. */
#include <string.h>
#include "opt.h"

static struct ir_func *fn;
static struct block *cb;                /* block being rewritten */
static struct ins *pos;                 /* new code goes before this one */
static loc_t loc;
static int *hi;                         /* high word of a pair, or -1 */
static struct ins **def;                /* the only definition of a vreg, or NULL */
static int nold;                        /* vregs that existed before the pass */

/* The one place that knows how scalars are passed. Words 0-7 are a0-a7, word
 * 8 + n is the n-th stack word. A two-word value takes consecutive words; it is
 * aligned to an even word on the stack and always in the variadic part. */
int abi_assign(struct abi_state *s, int it, int is_vararg)
{
    int w = s->words;

    if (it == IT_I64 || it == IT_F64) {
        if (is_vararg || w >= 8)
            w = (w + 1) & ~1;
        s->words = w + 2;
    } else {
        s->words = w + 1;
    }
    return w;
}

/* ---- emission --------------------------------------------------------- */

static struct ins *ins(int op, int dst)
{
    struct ins *i = new_ins(&bemem, op);

    i->loc = loc;
    i->dst = dst;
    if (dst >= 0)
        i->ty = IT_I32;
    ir_insert_before(cb, pos, i);
    return i;
}

static int tmp(void)
{
    return new_vreg(fn, IT_I32);
}

static void op1to(int dst, int op, int a)
{
    struct ins *i = ins(op, dst);

    i->a = a;
}

static void op2to(int dst, int op, int a, int b)
{
    struct ins *i = ins(op, dst);

    i->a = a;
    i->b = b;
    if (op >= IR_EQ && op <= IR_LEU)
        i->aty = IT_I32;
}

static int op2(int op, int a, int b)
{
    int d = tmp();

    op2to(d, op, a, b);
    return d;
}

static void constto(int dst, uint32_t v)
{
    struct ins *i = ins(IR_CONST, dst);

    i->imm = v;
}

static int konst(uint32_t v)
{
    int d = tmp();

    constto(d, v);
    return d;
}

static int op2i(int op, int a, uint32_t v)
{
    int k = konst(v);

    return op2(op, a, k);
}

static void copy(int dst, int src)
{
    if (dst != src)
        op1to(dst, IR_COPY, src);
}

/* The constant held by v, if known. */
static int is_const(int v, uint64_t *val)
{
    if (v >= nold || !def[v] || def[v]->op != IR_CONST)
        return 0;
    *val = def[v]->imm;
    return 1;
}

/* ---- calls ------------------------------------------------------------ */

static struct ins *call_words(struct symbol *callee, int target, int n)
{
    struct ins *i = ins(IR_CALL, -1);
    struct ir_call *c = NEW(&bemem, struct ir_call);

    i->sym = callee;
    i->a = target;
    i->x.call = c;
    c->args = NEWN(&bemem, int, n + 1);
    c->types = NEWN(&bemem, uint8_t, n + 1);
    c->locs = NEWN(&bemem, int16_t, n + 1);
    return i;
}

static void add_word(struct ir_call *c, int v, int word)
{
    c->args[c->nargs] = v;
    c->types[c->nargs] = IT_I32;
    c->locs[c->nargs++] = (int16_t)word;
}

/* Runtime helper with up to four argument words in a0-a3 (-1 = none). */
static struct ins *helper(const char *name, int dlo, int dhi, int a, int b, int c, int d)
{
    struct ins *i = call_words(runtime_symbol(name), -1, 4);
    int v[4], k;

    if (name[0] == '_')
        i->flags |= INS_PURE;           /* arithmetic, unlike memcpy and memset */

    v[0] = a;
    v[1] = b;
    v[2] = c;
    v[3] = d;
    for (k = 0; k < 4 && v[k] >= 0; k++)
        add_word(i->x.call, v[k], k);
    i->x.call->nfixed = k;
    i->dst = dlo;
    i->dst2 = dhi;
    i->ty = (uint8_t)(dhi >= 0 ? IT_I64 : IT_I32);
    return i;
}

static void lower_call(struct ins *i)
{
    struct ir_call *c = i->x.call;
    struct abi_state st;
    struct ins *n = call_words(i->sym, i->a, c->nargs * 2);
    int k;

    st.words = 0;
    for (k = 0; k < c->nargs; k++) {
        int v = c->args[k];
        int w = abi_assign(&st, c->types[k], c->variadic && k >= c->nfixed);
        add_word(n->x.call, v, w);
        if (hi[v] >= 0)
            add_word(n->x.call, hi[v], w + 1);
    }
    n->x.call->nfixed = n->x.call->nargs;
    n->x.call->variadic = c->variadic;
    n->dst = i->dst;
    n->ty = i->ty == IT_F32 ? IT_I32 : i->ty;
    if (i->dst >= 0)
        n->dst2 = hi[i->dst];
}

/* ---- memory ----------------------------------------------------------- */

static void load_piece(int dst, int base, uint32_t off, int mty, int align, int flags)
{
    struct ins *i;
    int size = mt_size(mty), k, v = -1;

    if ((1 << align) >= size) {
        i = ins(IR_LOAD, dst);
        i->a = base;
        i->imm = off;
        i->mty = (uint8_t)mty;
        i->align = (uint8_t)align;
        i->flags = (uint8_t)flags;
        return;
    }
    for (k = 0; k < size; k++) {        /* byte by byte, sign from the last one */
        int b = tmp();
        i = ins(IR_LOAD, b);
        i->a = base;
        i->imm = (off + (uint32_t)k) & 0xffffffffu;
        i->mty = k == size - 1 && mty == MT_S16 ? MT_S8 : MT_U8;
        i->flags = (uint8_t)flags;
        if (k)
            b = op2i(IR_SHL, b, 8u * (uint32_t)k);
        v = v < 0 ? b : op2(IR_OR, v, b);
    }
    copy(dst, v);
}

static void store_piece(int base, uint32_t off, int mty, int v, int align, int flags)
{
    struct ins *i;
    int size = mt_size(mty), k;

    if ((1 << align) >= size) {
        i = ins(IR_STORE, -1);
        i->a = base;
        i->b = v;
        i->imm = off;
        i->mty = (uint8_t)mty;
        i->align = (uint8_t)align;
        i->flags = (uint8_t)flags;
        return;
    }
    for (k = 0; k < size; k++) {
        int b = k ? op2i(IR_SHRU, v, 8u * (uint32_t)k) : v;
        i = ins(IR_STORE, -1);
        i->a = base;
        i->b = b;
        i->imm = (off + (uint32_t)k) & 0xffffffffu;
        i->mty = MT_U8;
        i->flags = (uint8_t)flags;
    }
}

static void lower_load(struct ins *i)
{
    uint32_t off = (uint32_t)i->imm;
    int al = i->align;

    if (i->mty == MT_I64 || i->mty == MT_F64) {
        int lo = i->dst == i->a ? tmp() : i->dst;
        if (al > 2)
            al = 2;
        load_piece(lo, i->a, off, MT_I32, al, i->flags);
        load_piece(hi[i->dst], i->a, off + 4, MT_I32, al, i->flags);
        copy(i->dst, lo);
    } else {
        load_piece(i->dst, i->a, off, i->mty == MT_F32 ? MT_I32 : i->mty, al, i->flags);
    }
}

static void lower_store(struct ins *i)
{
    uint32_t off = (uint32_t)i->imm;
    int al = i->align;

    if (i->mty == MT_I64 || i->mty == MT_F64) {
        if (al > 2)
            al = 2;
        store_piece(i->a, off, MT_I32, i->b, al, i->flags);
        store_piece(i->a, off + 4, MT_I32, hi[i->b], al, i->flags);
    } else {
        store_piece(i->a, off, i->mty == MT_F32 ? MT_I32 : i->mty, i->b, al, i->flags);
    }
}

static int chunk_size(uint32_t left, int align)
{
    if (left >= 4 && align >= 2)
        return 4;
    return left >= 2 && align >= 1 ? 2 : 1;
}

/* Number of accesses to cover n bytes with the given alignment. */
static uint32_t chunk_count(uint32_t n, int align)
{
    uint32_t c = 0;

    if (n > 64)
        return n;
    while (n > 0) {
        n -= (uint32_t)chunk_size(n, align);
        c++;
    }
    return c;
}

static void lower_memcpy(struct ins *i)
{
    uint32_t n = (uint32_t)i->imm, off = 0;

    if (chunk_count(n, i->align) <= 8) {
        while (off < n) {
            int c = chunk_size(n - off, i->align), t = tmp();
            int mty = c == 4 ? MT_I32 : c == 2 ? MT_U16 : MT_U8;
            load_piece(t, i->b, off, mty, 2, i->flags);
            store_piece(i->a, off, mty, t, 2, i->flags);
            off += (uint32_t)c;
        }
    } else {
        int k = konst(n);
        helper("memcpy", -1, -1, i->a, i->b, k, -1);
    }
}

static void lower_memzero(struct ins *i)
{
    uint32_t n = (uint32_t)i->imm, off = 0;
    int z = konst(0);

    if (chunk_count(n, i->align) <= 8) {
        while (off < n) {
            int c = chunk_size(n - off, i->align);
            store_piece(i->a, off, c == 4 ? MT_I32 : c == 2 ? MT_U16 : MT_U8, z, 2, i->flags);
            off += (uint32_t)c;
        }
    } else {
        int k = konst(n);
        helper("memset", -1, -1, i->a, z, k, -1);
    }
}

/* ---- 64-bit integers -------------------------------------------------- */

static void lower_shift64(struct ins *i)
{
    int al = i->a, ah = hi[i->a], dl = i->dst, dh = hi[i->dst], l, h, x, y;
    uint64_t k;

    if (!is_const(i->b, &k) || k > 63) {
        helper(i->op == IR_SHL ? "__ashldi3" : i->op == IR_SHRU ? "__lshrdi3" : "__ashrdi3", dl, dh,
               al, ah, i->b, -1);
        return;
    }
    if (k == 0) {
        copy(dl, al);
        copy(dh, ah);
        return;
    }
    if (i->op == IR_SHL) {
        if (k >= 32) {
            h = k == 32 ? al : op2i(IR_SHL, al, (uint32_t)k - 32);
            copy(dh, h);
            constto(dl, 0);
            return;
        }
        x = op2i(IR_SHL, ah, (uint32_t)k);
        y = op2i(IR_SHRU, al, 32 - (uint32_t)k);
        l = op2i(IR_SHL, al, (uint32_t)k);
        op2to(dh, IR_OR, x, y);
        copy(dl, l);
        return;
    }
    if (k >= 32) {
        l = k == 32 ? ah : op2i(i->op, ah, (uint32_t)k - 32);
        h = i->op == IR_SHRU ? konst(0) : op2i(IR_SHRS, ah, 31);
        copy(dl, l);
        copy(dh, h);
        return;
    }
    x = op2i(IR_SHRU, al, (uint32_t)k);
    y = op2i(IR_SHL, ah, 32 - (uint32_t)k);
    h = op2i(i->op, ah, (uint32_t)k);
    op2to(dl, IR_OR, x, y);
    copy(dh, h);
}

/* Is the 64-bit value v just the extension of its low word? */
static int extended(int v, int op)
{
    struct ins *d = v < nold ? def[v] : NULL;

    if (d && d->op == IR_CONST)
        return (d->imm >> 32) == (op == IR_SEXT && (d->imm >> 31 & 1) ? 0xffffffffu : 0);
    return d && d->op == op;
}

static void lower_arith64(struct ins *i)
{
    int al = i->a, ah = hi[i->a], bl = i->b, bh = i->b >= 0 ? hi[i->b] : -1;
    int dl = i->dst, dh = hi[i->dst], l, h, c, x;

    switch (i->op) {
    case IR_ADD:
        l = op2(IR_ADD, al, bl);
        c = op2(IR_LTU, l, bl);
        h = op2(IR_ADD, ah, bh);
        op2to(dh, IR_ADD, h, c);
        copy(dl, l);
        break;
    case IR_SUB:
        c = op2(IR_LTU, al, bl);
        l = op2(IR_SUB, al, bl);
        h = op2(IR_SUB, ah, bh);
        op2to(dh, IR_SUB, h, c);
        copy(dl, l);
        break;
    case IR_NEG:
        x = konst(0);
        c = op2(IR_NE, al, x);
        l = tmp();
        op1to(l, IR_NEG, al);
        h = tmp();
        op1to(h, IR_NEG, ah);
        op2to(dh, IR_SUB, h, c);
        copy(dl, l);
        break;
    case IR_MUL:
        if (extended(i->a, IR_SEXT) && extended(i->b, IR_SEXT)) {
            h = op2(IR_MULHS, al, bl);
            op2to(dl, IR_MUL, al, bl);
            copy(dh, h);
            break;
        }
        h = op2(IR_MULHU, al, bl);
        x = op2(IR_MUL, al, bh);
        h = op2(IR_ADD, h, x);
        x = op2(IR_MUL, ah, bl);
        l = op2(IR_MUL, al, bl);
        op2to(dh, IR_ADD, h, x);
        copy(dl, l);
        break;
    case IR_AND: case IR_OR: case IR_XOR:
        l = op2(i->op, al, bl);
        op2to(dh, i->op, ah, bh);
        copy(dl, l);
        break;
    case IR_NOT:
        op1to(dl, IR_NOT, al);
        op1to(dh, IR_NOT, ah);
        break;
    case IR_DIVS: helper("__divdi3", dl, dh, al, ah, bl, bh); break;
    case IR_DIVU: helper("__udivdi3", dl, dh, al, ah, bl, bh); break;
    case IR_REMS: helper("__moddi3", dl, dh, al, ah, bl, bh); break;
    case IR_REMU: helper("__umoddi3", dl, dh, al, ah, bl, bh); break;
    default:
        lower_shift64(i);
        break;
    }
}

static void lower_compare64(struct ins *i)
{
    int al = i->a, ah = hi[i->a], bl = i->b, bh = hi[i->b], x, y, z;
    int op = i->op;
    uint64_t k;

    if (op == IR_EQ || op == IR_NE) {
        if (is_const(i->b, &k) && k == 0) {
            x = op2(IR_OR, al, ah);
        } else {
            x = op2(IR_XOR, al, bl);
            y = op2(IR_XOR, ah, bh);
            x = op2(IR_OR, x, y);
        }
        z = konst(0);
        op2to(i->dst, op, x, z);
        return;
    }
    if (op == IR_LES || op == IR_LEU) { /* a <= b  is  !(b < a) */
        x = al; al = bl; bl = x;
        x = ah; ah = bh; bh = x;
    }
    x = op2(op == IR_LTS || op == IR_LES ? IR_LTS : IR_LTU, ah, bh);
    y = op2(IR_EQ, ah, bh);
    z = op2(IR_LTU, al, bl);
    y = op2(IR_AND, y, z);
    if (op == IR_LES || op == IR_LEU) {
        x = op2(IR_OR, x, y);
        z = konst(1);
        op2to(i->dst, IR_XOR, x, z);
    } else {
        op2to(i->dst, IR_OR, x, y);
    }
}

/* ---- floating point --------------------------------------------------- */

static void lower_fp(struct ins *i)
{
    static const char *const arith[][2] = {
        {"__addsf3", "__adddf3"}, {"__subsf3", "__subdf3"}, {"__mulsf3", "__muldf3"},
        {"__divsf3", "__divdf3"}
    };
    static const struct {
        const char *name[2];
        int op, swap;                   /* result op 0, or 0 op result */
    } cmp[] = {
        {{"__eqsf2", "__eqdf2"}, IR_EQ, 0}, {{"__nesf2", "__nedf2"}, IR_NE, 0},
        {{"__ltsf2", "__ltdf2"}, IR_LTS, 0}, {{"__lesf2", "__ledf2"}, IR_LES, 0},
        {{"__gtsf2", "__gtdf2"}, IR_LTS, 1}, {{"__gesf2", "__gedf2"}, IR_LES, 1}
    };
    int wide = hi[i->a] >= 0, r, z;

    if (i->op == IR_FNEG) {
        z = konst(0x80000000u);
        if (wide) {
            op2to(hi[i->dst], IR_XOR, hi[i->a], z);
            copy(i->dst, i->a);
        } else {
            op2to(i->dst, IR_XOR, i->a, z);
        }
        return;
    }
    if (i->op >= IR_FADD && i->op <= IR_FDIV) {
        const char *name = arith[i->op - IR_FADD][wide];
        if (wide)
            helper(name, i->dst, hi[i->dst], i->a, hi[i->a], i->b, hi[i->b]);
        else
            helper(name, i->dst, -1, i->a, i->b, -1, -1);
        return;
    }
    r = tmp();
    if (wide)
        helper(cmp[i->op - IR_FEQ].name[1], r, -1, i->a, hi[i->a], i->b, hi[i->b]);
    else
        helper(cmp[i->op - IR_FEQ].name[0], r, -1, i->a, i->b, -1, -1);
    z = konst(0);
    if (cmp[i->op - IR_FEQ].swap)
        op2to(i->dst, cmp[i->op - IR_FEQ].op, z, r);
    else
        op2to(i->dst, cmp[i->op - IR_FEQ].op, r, z);
}

static void lower_fpconv(struct ins *i, int to)
{
    static const char *const i2f[2][2][2] = {   /* [unsigned][i64][f64] */
        {{"__floatsisf", "__floatsidf"}, {"__floatdisf", "__floatdidf"}},
        {{"__floatunsisf", "__floatunsidf"}, {"__floatundisf", "__floatundidf"}}
    };
    static const char *const f2i[2][2][2] = {   /* [unsigned][f64][i64] */
        {{"__fixsfsi", "__fixsfdi"}, {"__fixdfsi", "__fixdfdi"}},
        {{"__fixunssfsi", "__fixunssfdi"}, {"__fixunsdfsi", "__fixunsdfdi"}}
    };
    int src = hi[i->a] >= 0, dst = to == IT_I64 || to == IT_F64;
    const char *name;

    if (i->op == IR_FCONV)
        name = dst ? "__extendsfdf2" : "__truncdfsf2";
    else if (i->op == IR_STOF || i->op == IR_UTOF)
        name = i2f[i->op == IR_UTOF][src][dst];
    else
        name = f2i[i->op == IR_FTOU][src][dst];
    helper(name, i->dst, dst ? hi[i->dst] : -1, i->a, src ? hi[i->a] : -1, -1, -1);
}

/* ---- switch ----------------------------------------------------------- */

static struct block *block_after(struct block *b)
{
    struct block *n = NEW(&bemem, struct block);

    n->id = fn->nblocks++;
    n->depth = b->depth;
    n->next = b->next;
    b->next = n;
    if (fn->lastb == b)
        fn->lastb = n;
    return n;
}

static void branch(int cond, struct block *t, struct block *f)
{
    struct ins *i = ins(IR_BR, -1);

    i->a = cond;
    i->t = t;
    i->f = f;
}

static void jump(struct block *t)
{
    struct ins *i = ins(IR_JMP, -1);

    i->t = t;
}

/* Decide between cases [lo, hi) at the end of block cb. */
static void switch_range(int v, struct ir_case *c, int lo, int hig, struct block *defb)
{
    int n = hig - lo;

    if (n == 0) {
        jump(defb);
    } else if (n >= 6 && c[hig - 1].val - c[lo].val < (uint32_t)n * 3) {
        /* table: the remaining IR_SWITCH has cases 0..size-1 and no default */
        uint32_t base = c[lo].val, size = c[hig - 1].val - base + 1, k;
        int x = base ? op2i(IR_SUB, v, base) : v;
        int in = op2i(IR_LTU, x, size), j = lo;
        struct block *t = block_after(cb);
        struct ins *i;
        branch(in, t, defb);
        cb = t;
        i = ins(IR_SWITCH, -1);
        i->a = x;
        i->t = defb;
        i->x.sw = NEW(&bemem, struct ir_switch);
        i->x.sw->n = (int)size;
        i->x.sw->cases = NEWN(&bemem, struct ir_case, size);
        for (k = 0; k < size; k++) {
            i->x.sw->cases[k].val = k;
            i->x.sw->cases[k].blk = c[j].val == base + k ? c[j++].blk : defb;
        }
    } else if (n <= 3) {
        int k;
        for (k = lo; k < hig; k++) {
            struct block *t = k + 1 < hig ? block_after(cb) : defb;
            int e = op2i(IR_EQ, v, c[k].val);
            branch(e, c[k].blk, t);
            if (k + 1 < hig)
                cb = t;
        }
    } else {
        int mid = lo + n / 2;
        int less = op2i(IR_LTU, v, c[mid].val);
        struct block *l = block_after(cb), *r;
        r = block_after(l);
        branch(less, l, r);
        /* the upper half first: block_after(l) must stay between l and r */
        cb = r;
        switch_range(v, c, mid, hig, defb);
        cb = l;
        switch_range(v, c, lo, mid, defb);
    }
}

/* The blocks from b up to 'after' replace the switch that ended b: the phis of its
 * targets get arguments for the new edges. */
static void switch_phis(struct block *b, struct block *after, struct ins *sw)
{
    struct block *q, *s, *seen = NULL;
    struct ins *p;
    int k, j, n = ir_nsuccs(sw);

    for (k = 0; k < n; k++) {
        s = ir_succ(sw, k);
        if (s->first->op != IR_PHI || s == seen)
            continue;
        seen = s;                       /* cases often share their target with the next */
        for (q = b->next; q != after; q = q->next) {
            for (j = ir_nsuccs(q->last) - 1; j >= 0 && ir_succ(q->last, j) != s; j--)
                ;
            if (j >= 0 && phi_index(s->first, q) < 0)
                for (p = s->first; p->op == IR_PHI; p = p->next)
                    phi_add(p, q, p->x.phi->args[phi_index(p, b)]);
        }
    }
}

/* ---- driver ----------------------------------------------------------- */

static int is_wide(int ty)
{
    return ty == IT_I64 || ty == IT_F64;
}

static int lower(struct ins *i)         /* 0: keep the instruction as it is */
{
    int d = i->dst;

    switch (i->op) {
    case IR_CONST:
        if (!is_wide(i->ty))
            break;
        constto(d, (uint32_t)(i->imm & 0xffffffffu));
        constto(hi[d], (uint32_t)(i->imm >> 32));
        return 1;
    case IR_COPY: case IR_BITCAST:
        if (hi[d] >= 0)
            copy(hi[d], hi[i->a]);
        copy(d, i->a);
        return 1;
    case IR_ADD: case IR_SUB: case IR_MUL: case IR_DIVS: case IR_DIVU: case IR_REMS: case IR_REMU:
    case IR_AND: case IR_OR: case IR_XOR: case IR_SHL: case IR_SHRS: case IR_SHRU: case IR_NEG:
    case IR_NOT:
        if (!is_wide(i->ty))
            break;
        lower_arith64(i);
        return 1;
    case IR_EQ: case IR_NE: case IR_LTS: case IR_LES: case IR_LTU: case IR_LEU:
        if (!is_wide(i->aty))
            break;
        lower_compare64(i);
        return 1;
    case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV: case IR_FNEG: case IR_FEQ: case IR_FNE:
    case IR_FLT: case IR_FLE: case IR_FGT: case IR_FGE:
        lower_fp(i);
        return 1;
    case IR_SEXT:
        op2to(hi[d], IR_SHRS, i->a, konst(31));
        copy(d, i->a);
        return 1;
    case IR_ZEXT:
        copy(d, i->a);
        constto(hi[d], 0);
        return 1;
    case IR_TRUNC:
        copy(d, i->a);
        return 1;
    case IR_STOF: case IR_UTOF: case IR_FTOS: case IR_FTOU: case IR_FCONV:
        lower_fpconv(i, i->ty);
        return 1;
    case IR_LOAD:
        lower_load(i);
        return 1;
    case IR_STORE:
        lower_store(i);
        return 1;
    case IR_MEMCPY:
        lower_memcpy(i);
        return 1;
    case IR_MEMZERO:
        lower_memzero(i);
        return 1;
    case IR_CALL:
        lower_call(i);
        return 1;
    case IR_PARAM: {
        struct abi_state st;
        int k, w = 0;
        st.words = 0;
        for (k = 0; k <= (int)i->imm; k++)
            w = abi_assign(&st, fn->ptypes[k], 0);
        i->imm = (uint64_t)w;
        i->dst2 = hi[d];
        i->ty = IT_I32;
        break;
    }
    case IR_RET:
        if (i->a >= 0)
            i->b = hi[i->a];
        break;
    case IR_PHI:
        if (hi[d] >= 0) {
            struct ins *h = ins(IR_PHI, hi[d]);
            struct ir_phi *p = NEW(&bemem, struct ir_phi);
            int k;
            p->n = i->x.phi->n;
            p->preds = i->x.phi->preds;
            p->args = NEWN(&bemem, int, p->n + 1);
            for (k = 0; k < p->n; k++)
                p->args[k] = hi[i->x.phi->args[k]];
            h->x.phi = p;
            i->mty = MT_NONE;
        }
        i->ty = IT_I32;
        break;
    default:
        break;
    }
    i->ty = i->ty == IT_F32 ? IT_I32 : i->ty;
    return 0;
}

static void count_defs(void)
{
    struct block *b;
    struct ins *i;
    uint8_t *many = NEWN(&bemem, uint8_t, nold + 1);

    def = NEWN(&bemem, struct ins *, nold + 1);
    for (b = fn->blocks; b; b = b->next)
        for (i = b->first; i; i = i->next)
            if (i->dst >= 0) {
                if (def[i->dst] || many[i->dst]) {
                    many[i->dst] = 1;
                    def[i->dst] = NULL;
                } else {
                    def[i->dst] = i;
                }
            }
}

void legalize(struct ir_func *f)
{
    struct block *b, *after;
    struct ins *i, *next;
    struct abi_state st;
    int k;

    fn = f;
    nold = f->nvregs;
    count_defs();
    hi = NEWN(&bemem, int, nold + 1);
    for (k = 0; k < nold; k++) {
        int wide = is_wide(f->vtypes[k]);
        f->vtypes[k] = IT_I32;
        hi[k] = wide ? new_vreg(f, IT_I32) : -1;
    }
    st.words = 0;
    for (k = 0; k < f->nparams; k++)
        abi_assign(&st, f->ptypes[k], 0);
    f->va_words = st.words;
    for (b = f->blocks; b; b = after) {
        after = b->next;
        for (i = b->first; i; i = next) {
            next = i->next;
            loc = i->loc;
            cb = b;
            if (i->op == IR_SWITCH) {
                struct ir_switch *sw = i->x.sw;
                int v = i->a;
                struct block *defb = i->t;
                ir_remove(b, i);
                pos = NULL;
                switch_range(v, sw->cases, 0, sw->n, defb);
                if (f->ssa)
                    switch_phis(b, after, i);
                break;
            }
            pos = i;
            if (lower(i))
                ir_remove(b, i);
        }
    }
    /* definitions now deleted or changed must not be consulted again */
    def = NULL;
}
