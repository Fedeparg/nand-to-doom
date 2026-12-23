/* Instruction selection: legalised IR to machine IR.
 * Constants, slot addresses and symbol addresses with a single definition are
 * not computed where they are defined but folded into their users or
 * materialised there (at most once per block between calls). */
#include <string.h>
#include "mach.h"

static struct mfunc *m;
static struct ir_func *fn;
static struct ins **def;                /* single definition of a vreg, or NULL */
static int *nuses;
static int *branches;                   /* how many of the uses are conditions of branches */
static int *mat;                        /* register holding a materialised vreg ... */
static int *mat_epoch;                  /* ... if this matches the current epoch */
static int epoch;
static int nir;                         /* IR vregs */
static int64_t *access_off;             /* see ir_access_offsets() */

/* ---- emission --------------------------------------------------------- */

static struct mins *put(int op)
{
    struct mins *i;

    if (m->ncode == m->capcode) {
        m->capcode = m->capcode ? m->capcode * 2 : 1024;
        m->code = xrealloc(m->code, (size_t)m->capcode * sizeof *m->code);
    }
    i = &m->code[m->ncode++];
    memset(i, 0, sizeof *i);
    i->op = (uint8_t)op;
    i->rd = i->rs1 = i->rs2 = -1;
    i->slot = -1;
    i->target = -1;
    return i;
}

static int new_reg(void)
{
    return m->nregs++;
}

static void put_rr(int op, int rd, int rs1, int rs2)
{
    struct mins *i = put(op);

    i->rd = rd;
    i->rs1 = rs1;
    i->rs2 = rs2;
}

static void put_ri(int op, int rd, int rs1, uint32_t imm)
{
    struct mins *i = put(op);

    i->rd = rd;
    i->rs1 = rs1;
    i->imm = (int32_t)imm;
}

static void put_mv(int rd, int rs)
{
    struct mins *i = put(M_MV);

    i->rd = rd;
    i->rs1 = rs;
}

static int fits12(uint32_t v)
{
    return v + 2048u < 4096u;
}

/* ---- operands --------------------------------------------------------- */

static int vreg(int v)
{
    return FIRST_VREG + v;
}

static struct ins *foldable(int v)      /* definition that is materialised on demand */
{
    struct ins *d = def[v];

    if (d && (d->op == IR_CONST || d->op == IR_SLOT || d->op == IR_SYM))
        return d;
    return NULL;
}

static int const_of(int v, uint32_t *k)
{
    struct ins *d = def[v];

    if (!d || d->op != IR_CONST)
        return 0;
    *k = (uint32_t)(d->imm & 0xffffffffu);
    return 1;
}

static void put_const(int rd, uint32_t k)
{
    if (k == 0)
        put_mv(rd, R_ZERO);
    else
        put_ri(M_LI, rd, -1, k);
}

/* Compute a foldable definition into rd. */
static void materialise(int rd, struct ins *d)
{
    struct mins *i;

    if (d->op == IR_CONST) {
        put_const(rd, (uint32_t)(d->imm & 0xffffffffu));
    } else if (d->op == IR_SLOT) {
        i = put(M_ADDI);
        i->mode = A_SLOT;
        i->rd = rd;
        i->slot = (int16_t)d->slot;
        i->imm = (int32_t)(uint32_t)d->imm;
    } else {
        i = put(M_LA);
        i->rd = rd;
        i->u.sym = d->sym;
        i->imm = (int32_t)(uint32_t)d->imm;
    }
}

/* Register with the value of v. */
static int use(int v)
{
    struct ins *d = foldable(v);

    if (!d)
        return vreg(v);
    if (d->op == IR_CONST && (d->imm & 0xffffffffu) == 0)
        return R_ZERO;
    if (mat_epoch[v] != epoch) {
        int r = new_reg();
        materialise(r, d);
        mat[v] = r;
        mat_epoch[v] = epoch;
    }
    return mat[v];
}

static void move_to(int rd, int v)      /* into a given (physical) register */
{
    struct ins *d = foldable(v);

    if (d && mat_epoch[v] != epoch)
        materialise(rd, d);
    else
        put_mv(rd, use(v));
}

/* Symbol among the operands of the addition d if its result only serves as an address
 * with one offset: then the low part of the symbol can go into the accesses. */
static struct ins *indexed(struct ins *d)
{
    struct ins *s;

    if (!d || d->op != IR_ADD || access_off[d->dst] < 0)
        return NULL;
    if ((s = foldable(d->b)) != NULL && s->op == IR_SYM && !foldable(d->a))
        return s;
    if ((s = foldable(d->a)) != NULL && s->op == IR_SYM && !foldable(d->b))
        return s;
    if ((s = def[d->b]) != NULL && s->op == IR_HI)
        return s;
    return NULL;
}

static void put_hi(int rd, struct symbol *s, uint32_t off)
{
    struct mins *i = put(M_LUI);

    i->rd = rd;
    i->u.sym = s;
    i->imm = (int32_t)off;
}

/* ---- arithmetic ------------------------------------------------------- */

static int log2_exact(uint32_t k)
{
    int n = 0;

    if (k == 0 || (k & (k - 1)))
        return -1;
    while (!(k & 1)) {
        k >>= 1;
        n++;
    }
    return n;
}

static void sel_binary(struct ins *i)
{
    static const uint8_t rr[] = {
        M_ADD, M_SUB, M_MUL, M_DIV, M_DIVU, M_REM, M_REMU, M_AND, M_OR, M_XOR, M_SLL, M_SRA, M_SRL
    };
    int rd = vreg(i->dst), a = i->a, b = i->b, n, ra;
    uint32_t k;

    if (i->op == IR_MULHU || i->op == IR_MULHS) {
        ra = use(a);
        n = use(b);
        put_rr(i->op == IR_MULHU ? M_MULHU : M_MULH, rd, ra, n);
        return;
    }
    if (i->op == IR_ADD && indexed(i) && indexed(i)->op == IR_SYM) {
        struct ins *s = indexed(i);
        ra = use(s == foldable(b) ? a : b);
        n = new_reg();
        put_hi(n, s->sym, (uint32_t)((s->imm + (uint64_t)access_off[i->dst]) & 0xffffffffu));
        put_rr(M_ADD, rd, ra, n);
        return;
    }
    if ((i->op == IR_ADD || i->op == IR_AND || i->op == IR_OR || i->op == IR_XOR || i->op == IR_MUL)
        && const_of(a, &k) && !const_of(b, &k)) {
        n = a;
        a = b;
        b = n;
    }
    if (const_of(b, &k)) {
        switch (i->op) {
        case IR_ADD: case IR_SUB:
            if (i->op == IR_SUB)
                k = 0u - k;
            if (fits12(k)) {
                put_ri(M_ADDI, rd, use(a), k);
                return;
            }
            break;
        case IR_AND: case IR_OR: case IR_XOR:
            if (fits12(k)) {
                put_ri(i->op == IR_AND ? M_ANDI : i->op == IR_OR ? M_ORI : M_XORI, rd, use(a), k);
                return;
            }
            break;
        case IR_SHL: case IR_SHRS: case IR_SHRU:
            put_ri(i->op == IR_SHL ? M_SLLI : i->op == IR_SHRS ? M_SRAI : M_SRLI, rd, use(a), k & 31);
            return;
        case IR_MUL: case IR_DIVU:
            n = log2_exact(k);
            if (n >= 0) {
                put_ri(i->op == IR_MUL ? M_SLLI : M_SRLI, rd, use(a), (uint32_t)n);
                return;
            }
            break;
        case IR_REMU:
            if (log2_exact(k) >= 0 && fits12(k - 1)) {
                put_ri(M_ANDI, rd, use(a), k - 1);
                return;
            }
            break;
        default:
            break;
        }
    }
    ra = use(a);
    n = use(b);
    put_rr(rr[i->op - IR_ADD], rd, ra, n);
}

static void sel_compare(struct ins *i)
{
    int rd = vreg(i->dst), a = i->a, b = i->b, t, ra, rb;
    uint32_t k;

    switch (i->op) {
    case IR_EQ: case IR_NE:
        if (const_of(a, &k)) {
            t = a;
            a = b;
            b = t;
        }
        if (const_of(b, &k)) {
            t = use(a);
            if (k != 0) {
                int x = new_reg();
                if (fits12(0u - k)) {
                    put_ri(M_ADDI, x, t, 0u - k);
                } else {
                    rb = use(b);
                    put_rr(M_XOR, x, t, rb);
                }
                t = x;
            }
        } else {
            ra = use(a);
            rb = use(b);
            t = new_reg();
            put_rr(M_XOR, t, ra, rb);
        }
        if (i->op == IR_EQ)
            put_ri(M_SLTIU, rd, t, 1);
        else
            put_rr(M_SLTU, rd, R_ZERO, t);
        return;
    case IR_LTS: case IR_LTU:
        if (const_of(b, &k) && fits12(k)) {
            put_ri(i->op == IR_LTS ? M_SLTI : M_SLTIU, rd, use(a), k);
            return;
        }
        ra = use(a);
        rb = use(b);
        put_rr(i->op == IR_LTS ? M_SLT : M_SLTU, rd, ra, rb);
        return;
    default:                            /* a <= k is a < k + 1, else !(b < a) */
        if (const_of(b, &k) && k != (i->op == IR_LES ? 0x7fffffffu : 0xffffffffu) && fits12(k + 1)) {
            put_ri(i->op == IR_LES ? M_SLTI : M_SLTIU, rd, use(a), k + 1);
            return;
        }
        ra = use(a);
        rb = use(b);
        t = new_reg();
        put_rr(i->op == IR_LES ? M_SLT : M_SLTU, t, rb, ra);
        put_ri(M_XORI, rd, t, 1);
        return;
    }
}

/* ---- memory ----------------------------------------------------------- */

static void sel_memory(struct ins *i)
{
    static const uint8_t load[] = {0, M_LB, M_LBU, M_LH, M_LHU, M_LW};
    static const uint8_t store[] = {0, M_SB, M_SB, M_SH, M_SH, M_SW};
    int is_load = i->op == IR_LOAD, val = -1, base = -1, mode = A_IMM;
    uint32_t off = (uint32_t)(i->imm & 0xffffffffu);
    struct ins *d = foldable(i->a), *x = indexed(def[i->a]);
    struct mins *n;

    if (!is_load)
        val = use(i->b);
    if (d && d->op == IR_SLOT) {
        off += (uint32_t)(d->imm & 0xffffffffu);
        mode = A_SLOT;
    } else if (d && d->op == IR_SYM) {
        off += (uint32_t)(d->imm & 0xffffffffu);
        if (is_load) {
            mode = A_SYM;
        } else {
            base = new_reg();
            put_hi(base, d->sym, off);
            mode = A_LO;
        }
    } else if (i->sym) {
        base = use(i->a);
        mode = A_LO;
        d = i;
    } else if (x) {
        off = (uint32_t)((x->op == IR_HI ? x->imm : x->imm + off) & 0xffffffffu);
        base = vreg(i->a);
        mode = A_LO;
        d = x;
    } else {
        if (d) {                        /* absolute address */
            uint32_t k = off + (uint32_t)(d->imm & 0xffffffffu);
            uint32_t lo = (k & 0xfff) ^ 0x800;
            off = lo - 0x800;
            if (k - off == 0) {
                base = R_ZERO;
            } else {
                base = new_reg();
                put_const(base, k - off);
            }
        } else {
            base = use(i->a);
        }
        if (!fits12(off)) {
            int t = new_reg(), r;
            put_const(t, off);
            r = new_reg();
            put_rr(M_ADD, r, base, t);
            base = r;
            off = 0;
        }
    }
    n = put(is_load ? load[i->mty] : store[i->mty]);
    n->mode = (uint8_t)mode;
    n->rd = is_load ? vreg(i->dst) : -1;
    n->rs1 = base;
    n->rs2 = val;
    n->imm = (int32_t)off;
    if (mode == A_SLOT)
        n->slot = (int16_t)d->slot;
    if (mode == A_SYM || mode == A_LO)
        n->u.sym = d->sym;
}

/* ---- calls ------------------------------------------------------------ */

static void sel_call(struct ins *i)
{
    struct ir_call *c = i->x.call;
    struct mins *n;
    int k, nregs = 0, target = -1;
    uint32_t stack = 0;

    if (!i->sym)
        target = use(i->a);
    for (k = 0; k < c->nargs; k++) {    /* stack words first: they need registers */
        if (c->locs[k] >= 8) {
            int r = use(c->args[k]);
            uint32_t off = (uint32_t)(c->locs[k] - 8) * 4;
            n = put(M_SW);
            n->mode = A_OUT;
            n->rs2 = r;
            n->imm = (int32_t)off;
            if (off + 4 > stack)
                stack = off + 4;
        }
    }
    for (k = 0; k < c->nargs; k++) {
        if (c->locs[k] < 8) {
            move_to(R_A0 + c->locs[k], c->args[k]);
            nregs |= 1 << c->locs[k];
        }
    }
    if (stack > m->out_size)
        m->out_size = stack;
    n = put(M_CALL);
    n->u.sym = i->sym;
    n->rs1 = target;
    n->imm = nregs;
    m->has_calls = 1;
    epoch++;                            /* do not keep addresses alive across calls */
    if (i->dst >= 0 && nuses[i->dst])
        put_mv(vreg(i->dst), R_A0);
    if (i->dst2 >= 0 && nuses[i->dst2])
        put_mv(vreg(i->dst2), R_A0 + 1);
}

/* ---- control ---------------------------------------------------------- */

static void put_branch(int op, int a, int b, struct block *t)
{
    struct mins *i = put(op);

    i->rs1 = a;
    i->rs2 = b;
    i->target = t->id;
}

static int invert(int op)
{
    switch (op) {
    case M_BEQ: return M_BNE;
    case M_BNE: return M_BEQ;
    case M_BLT: return M_BGE;
    case M_BGE: return M_BLT;
    case M_BLTU: return M_BGEU;
    default: return M_BLTU;
    }
}

static void sel_branch(struct ins *i, struct block *next)
{
    struct ins *c = def[i->a];
    int op = M_BNE, a, b;

    if (c && (c->flags & INS_FUSED)) {
        a = use(c->a);
        b = use(c->b);
        switch (c->op) {
        case IR_EQ: op = M_BEQ; break;
        case IR_NE: op = M_BNE; break;
        case IR_LTS: op = M_BLT; break;
        case IR_LTU: op = M_BLTU; break;
        default: {                      /* a <= b  is  b >= a */
            int t = a;
            a = b;
            b = t;
            op = c->op == IR_LES ? M_BGE : M_BGEU;
            break;
        }
        }
    } else {
        a = use(i->a);
        b = R_ZERO;
    }
    if (i->t == next) {
        put_branch(invert(op), a, b, i->f);
        return;
    }
    put_branch(op, a, b, i->t);
    if (i->f != next)
        put(M_J)->target = i->f->id;
}

static void sel_return(struct ins *i)
{
    int n = 0;

    if (i->a >= 0) {
        int lo = i->a, hi = i->b;
        if (hi >= 0) {
            move_to(R_A0 + 1, hi);
            n = 2;
        }
        move_to(R_A0, lo);
        n |= 1;
    }
    put(M_RET)->imm = n;
}

/* ---- instructions ----------------------------------------------------- */

static void sel_ins(struct ins *i, struct block *next)
{
    int rd = i->dst >= 0 ? vreg(i->dst) : -1, r;
    struct mins *n;

    if (i->flags & INS_FUSED)
        return;
    if (i->dst >= 0 && nuses[i->dst] == 0 && (i->dst2 < 0 || nuses[i->dst2] == 0) && ir_is_pure(i) && i->op != IR_PARAM)
        return;
    switch (i->op) {
    case IR_NOP:
        break;
    case IR_CONST: case IR_SLOT: case IR_SYM:
        if (!foldable(i->dst))
            materialise(rd, i);
        break;
    case IR_HI:
        put_hi(rd, i->sym, (uint32_t)(i->imm & 0xffffffffu));
        break;
    case IR_COPY:
        move_to(rd, i->a);
        break;
    case IR_ADD: case IR_SUB: case IR_MUL: case IR_DIVS: case IR_DIVU: case IR_REMS: case IR_REMU:
    case IR_AND: case IR_OR: case IR_XOR: case IR_SHL: case IR_SHRS: case IR_SHRU: case IR_MULHU:
    case IR_MULHS:
        sel_binary(i);
        break;
    case IR_NEG:
        put_rr(M_SUB, rd, R_ZERO, use(i->a));
        break;
    case IR_NOT:
        put_ri(M_XORI, rd, use(i->a), 0xffffffffu);
        break;
    case IR_EQ: case IR_NE: case IR_LTS: case IR_LES: case IR_LTU: case IR_LEU:
        sel_compare(i);
        break;
    case IR_ZEXT8:
        put_ri(M_ANDI, rd, use(i->a), 255);
        break;
    case IR_SEXT8: case IR_SEXT16: case IR_ZEXT16: {
        uint32_t k = i->op == IR_SEXT8 ? 24 : 16;
        int s = use(i->a);
        r = new_reg();
        put_ri(M_SLLI, r, s, k);
        put_ri(i->op == IR_ZEXT16 ? M_SRLI : M_SRAI, rd, r, k);
        break;
    }
    case IR_LOAD: case IR_STORE:
        sel_memory(i);
        break;
    case IR_CALL:
        sel_call(i);
        break;
    case IR_PARAM:                      /* registers were moved at function entry */
        break;
    case IR_VASTART:
        n = put(M_ADDI);
        n->rd = rd;
        n->mode = A_IN;
        n->imm = fn->va_words * 4;
        break;
    case IR_ALLOCA: {
        int s = use(i->a);
        r = new_reg();
        put_ri(M_ADDI, r, s, 15);
        s = new_reg();
        put_ri(M_ANDI, s, r, 0xfffffff0u);
        put_rr(M_SUB, R_SP, R_SP, s);
        n = put(M_ADDI);
        n->rd = rd;
        n->mode = A_OUT;
        break;
    }
    case IR_STACKSAVE:
        put_mv(rd, R_SP);
        break;
    case IR_STACKRESTORE:
        put_mv(R_SP, use(i->a));
        break;
    case IR_FRAMEADDR:
        if (i->imm) {                   /* from where the prologue saves ra: a call changes the register */
            m->has_calls = m->uses_ra = 1;
            n = put(M_LW);
            n->rd = rd;
            n->mode = A_IN;
            n->imm = 28 - (fn->variadic && fn->va_words < 8 ? 4 * (8 - fn->va_words) : 0);
        } else {
            n = put(M_ADDI);
            n->rd = rd;
            n->mode = A_IN;
            n->imm = 32;
        }
        break;
    case IR_JMP:
        if (i->t != next)
            put(M_J)->target = i->t->id;
        break;
    case IR_BR:
        sel_branch(i, next);
        break;
    case IR_SWITCH: {
        int s = use(i->a);
        n = put(M_JTAB);
        n->rs1 = s;
        n->u.sw = i->x.sw;
        break;
    }
    case IR_RET:
        sel_return(i);
        break;
    case IR_TRAP:
        put(M_EBREAK);
        break;
    default:
        ice(irop_name[i->op]);
    }
}

/* ---- analysis --------------------------------------------------------- */

static void count_use(int *v, void *ctx)
{
    (void)ctx;
    nuses[*v]++;
}

static void note_def(int v, struct ins *i, int *ndefs)
{
    if (v >= 0) {
        ndefs[v]++;
        def[v] = ndefs[v] == 1 ? i : NULL;
    }
}

static void analyse(void)
{
    struct block *b;
    struct ins *i;
    int *ndefs = NEWN(&bemem, int, nir + 1);

    def = NEWN(&bemem, struct ins *, nir + 1);
    nuses = NEWN(&bemem, int, nir + 1);
    branches = NEWN(&bemem, int, nir + 1);
    mat = NEWN(&bemem, int, nir + 1);
    mat_epoch = NEWN(&bemem, int, nir + 1);
    access_off = ir_access_offsets(fn, &bemem);
    for (b = fn->blocks; b; b = b->next)
        for (i = b->first; i; i = i->next) {
            i->flags &= (uint8_t)~INS_FUSED;
            if (i->op == IR_BR)
                branches[i->a]++;
            note_def(i->dst, i, ndefs);
            note_def(i->dst2, i, ndefs);
            ir_uses(i, count_use, NULL);
        }
    /* A comparison used only by the branch ending its block becomes part of it,
     * provided its operands cannot change in between. */
    for (b = fn->blocks; b; b = b->next) {
        struct ins *c, *t = b->last, *p;
        if (t->op != IR_BR || !(c = def[t->a]) || c->op < IR_EQ || c->op > IR_LEU)
            continue;
        if (opt_level > 0) {
            /* In code that was in SSA form, operands with one definition cannot change
             * between the comparison and any branch on it. */
            if (nuses[t->a] == branches[t->a] && def[c->a] && def[c->b])
                c->flags |= INS_FUSED;
            continue;
        }
        if (nuses[t->a] != 1)
            continue;
        for (p = t->prev; p && p != c; p = p->prev)
            if (p->dst >= 0 && (p->dst == c->a || p->dst == c->b))
                break;
        if (p == c && c != NULL)
            c->flags |= INS_FUSED;
    }
}

static void entry_params(void)
{
    struct ins *i;
    struct mins *n;
    int k;

    for (i = fn->blocks->first; i; i = i->next) {
        if (i->op != IR_PARAM)
            continue;
        for (k = 0; k < 2; k++) {
            int v = k ? i->dst2 : i->dst, w = (int)i->imm + k;
            if (v < 0 || nuses[v] == 0 || w >= 8)
                continue;
            put_mv(vreg(v), R_A0 + w);
        }
    }
    for (i = fn->blocks->first; i; i = i->next) {
        if (i->op != IR_PARAM)
            continue;
        for (k = 0; k < 2; k++) {
            int v = k ? i->dst2 : i->dst, w = (int)i->imm + k;
            if (v < 0 || nuses[v] == 0 || w < 8)
                continue;
            n = put(M_LW);
            n->mode = A_IN;
            n->rd = vreg(v);
            n->imm = w * 4;
        }
    }
}

/* The only way into the loop with header h, if it ends in a jump. */
static int preheader_of(struct block *h)
{
    int k, n = 0, id = -1;

    for (k = 0; k < h->npreds; k++) {
        struct block *p = h->preds[k], *q = p->is_head ? p : p->head;
        while (q && q != h)
            q = q->head;
        if (!q) {
            n++;
            id = p->last->op == IR_JMP ? p->id : -1;
        }
    }
    return n == 1 ? id : -1;
}

void isel(struct mfunc *mf, struct ir_func *f)
{
    struct block *b;
    struct ins *i;
    int k;

    m = mf;
    fn = f;
    nir = f->nvregs;
    epoch = 0;
    m->ir = f;
    m->ncode = 0;
    m->nregs = FIRST_VREG + nir;
    m->out_size = 0;
    m->has_calls = m->uses_ra = 0;
    m->nblocks = f->nblocks;
    m->blocks = NEWN(&bemem, struct mblock, f->nblocks);
    analyse();
    for (b = f->blocks; b; b = b->next) {
        struct mblock *mb = &m->blocks[b->id];
        mb->first = m->ncode;
        mb->freq = b->freq ? b->freq : (uint32_t)256 << 3 * (b->depth > 4 ? 4 : b->depth);
        epoch++;
        if (b == f->blocks)
            entry_params();
        for (i = b->first; i; i = i->next)
            sel_ins(i, b->next);
        mb->end = m->ncode;
        mb->head = b->head ? b->head->id : -1;
        mb->is_head = b->is_head;
        mb->entry = b->is_head ? preheader_of(b) : -1;
        mb->nsucc = ir_nsuccs(b->last);
        mb->succ = NEWN(&bemem, int, mb->nsucc + 1);
        for (k = 0; k < mb->nsucc; k++)
            mb->succ[k] = ir_succ(b->last, k)->id;
    }
    /* A block from alloca lies above the arguments passed on the stack, whose size is known now. */
    for (k = 0; k < m->ncode; k++)
        if (m->code[k].op == M_ADDI && m->code[k].mode == A_OUT)
            m->code[k].imm = (int32_t)((m->out_size + 15) & ~15u);
}
