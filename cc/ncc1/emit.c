/* Assembly output: frames, spill code, branch ranges, data. */
#include <string.h>
#include "mach.h"

static struct mfunc *m;
static struct buf *out;
static uint32_t bytes;                  /* upper bound of the code emitted so far */
static int func_no;
static uint32_t *block_pos;             /* from the measuring pass */
static int measuring;
#define REACH 4000                      /* of a conditional branch, 4094 in fact */

static uint32_t frame;                  /* CFA - sp */
static uint32_t save_size;              /* top part: saved registers, variadic words */
static int use_fp;

static const char *const rname[32] = {
    "zero", "ra", "sp", "gp", "tp", "t0", "t1", "t2", "s0", "s1", "a0", "a1", "a2", "a3", "a4",
    "a5", "a6", "a7", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "s9", "s10", "s11", "t3", "t4",
    "t5", "t6"
};

static const char *const mname[M_NOPS] = {
    "nop", "add", "sub", "sll", "slt", "sltu", "xor", "srl", "sra", "or", "and", "mul", "mulhu", "mulh",
    "div", "divu", "rem", "remu", "addi", "slti", "sltiu", "xori", "ori", "andi", "slli", "srli",
    "srai", "lb", "lbu", "lh", "lhu", "lw", "sb", "sh", "sw", "li", "lui", "la", "mv", "beq", "bne",
    "blt", "bge", "bltu", "bgeu", "j", "jtab", "call", "ret", "ebreak"
};

/* ---- instructions ----------------------------------------------------- */

static int fits12(int32_t v)
{
    return v >= -2048 && v <= 2047;
}

/* Most of the text comes from these: mnem() makes room for a whole instruction (without
 * symbol names, those go through buf_puts) and the others just append. */
static void str(const char *s)
{
    unsigned char *p = out->p + out->len, *q = p;

    for (; *s; s++)
        *q++ = (unsigned char)*s;
    out->len += (size_t)(q - p);
}

static void num(int32_t v)
{
    uint32_t u = v < 0 ? 0u - (uint32_t)v : (uint32_t)v;
    char t[12], *q = t + sizeof t;

    *--q = 0;
    do {
        *--q = (char)('0' + u % 10);
        u /= 10;
    } while (u);
    if (v < 0)
        *--q = '-';
    str(q);
}

static void mnem(const char *op)
{
    buf_need(out, 128);
    str("\t");
    str(op);
    str("\t");
}

static void two(const char *op, int a, int b)
{
    mnem(op);
    str(rname[a]);
    str(", ");
    str(rname[b]);
}

static void rrr(const char *op, int rd, int rs1, int rs2)
{
    two(op, rd, rs1);
    str(", ");
    str(rname[rs2]);
    str("\n");
    bytes += 4;
}

static void rri(const char *op, int rd, int rs1, int32_t imm)
{
    two(op, rd, rs1);
    str(", ");
    num(imm);
    str("\n");
    bytes += 4;
}

static void li(int rd, int32_t imm)
{
    mnem("li");
    str(rname[rd]);
    str(", ");
    num(imm);
    str("\n");
    bytes += fits12(imm) ? 4 : 8;
}

static void mv(int rd, int rs)
{
    if (rd == rs)
        return;
    if (rs == R_ZERO) {
        li(rd, 0);
        return;
    }
    two("mv", rd, rs);
    str("\n");
    bytes += 4;
}

static void mem(const char *op, int r, int base, int32_t off)
{
    mnem(op);
    str(rname[r]);
    str(", ");
    num(off);
    str("(");
    str(rname[base]);
    str(")\n");
    bytes += 4;
}

/* Load or store at base + off for any offset, using scratch for far ones. */
static void mem_far(const char *op, int r, int base, int32_t off, int scratch)
{
    if (!fits12(off)) {
        li(scratch, off);
        rrr("add", scratch, scratch, base);
        base = scratch;
        off = 0;
    }
    mem(op, r, base, off);
}

static void add_far(int rd, int base, int32_t off, int scratch)
{
    if (off == 0) {
        mv(rd, base);
    } else if (fits12(off)) {
        rri("addi", rd, base, off);
    } else {
        li(scratch, off);
        rrr("add", rd, base, scratch);
    }
}

static void sym_ref(struct symbol *s, int32_t add)
{
    buf_puts(out, s->asmname);
    if (add > 0)
        buf_fmt(out, "+%d", (int)add);
    else if (add < 0)
        buf_fmt(out, "%d", (int)add);
}

/* A label with what goes around it, short. */
static void label(const char *before, int id, const char *after)
{
    buf_need(out, 64);
    str(before);
    str(".L");
    num(func_no);
    str("_");
    num(id);
    str(after);
}

static void jump(int target)
{
    mnem("j");
    label("", target, "\n");
    bytes += 4;
}

/* Counts as two instructions everywhere, so that distances are never taken for shorter than
 * they are. The first pass takes all targets for near. */
static void cond_branch(const char *op, const char *inverse, int a, int b, int target)
{
    uint32_t to = measuring ? bytes : block_pos[target], d = to > bytes ? to - bytes : bytes - to;

    if (d < REACH) {
        two(op, a, b);
        label(", ", target, "\n");
        bytes += 8;
        return;
    }
    /* out of reach: skip over an unconditional jump */
    two(inverse, a, b);
    str(", 1f\n");
    bytes += 4;
    jump(target);
    buf_puts(out, "1:\n");
}

/* ---- frame ------------------------------------------------------------ */

static void frame_ref(int mode, int slot, int32_t imm, int *base, int32_t *off)
{
    uint32_t o = (uint32_t)imm;

    switch (mode) {
    case A_SLOT:
        o += (uint32_t)m->ir->slots[slot].off;
        break;
    case A_IN:
        o += frame - 32;
        break;
    default:                            /* A_OUT */
        *base = R_SP;
        *off = imm;
        return;
    }
    if (use_fp) {
        *base = R_S0;
        o -= frame;
    } else {
        *base = R_SP;
    }
    *off = (int32_t)o;
}

static void layout_frame(void)
{
    struct ir_func *f = m->ir;
    uint8_t *used = NEWN(&bemem, uint8_t, f->nslots + 1);
    uint32_t off = (m->out_size + 15) & ~15u, n = 0;
    int i;

    for (i = 0; i < m->ncode; i++)
        if (m->code[i].slot >= 0)
            used[m->code[i].slot] = 1;
    for (i = 0; i < m->nregs; i++)
        if (m->spill[i] >= 0)
            used[m->spill[i]] = 1;
    for (i = 0; i < m->nsaves; i++)
        used[m->saves[i].slot] = 1;
    for (i = 0; i < f->nslots; i++) {
        struct slot *s = &f->slots[i];
        if (!used[i])
            continue;
        off = (off + s->align - 1) & ~(s->align - 1);
        s->off = (int32_t)off;
        if (s->size > 0x7fffff00u - off)
            error_at(f->sym->loc, "the stack frame of '%s' is too large", f->sym->asmname);
        else
            off += s->size;
    }
    off = (off + 15) & ~15u;
    use_fp = f->has_alloca;
    if (use_fp)
        m->used_saved |= 1u << R_S0;
    for (i = 0; i < 32; i++)
        if (m->used_saved >> i & 1)
            n += 4;
    if (m->has_calls)
        n += 4;
    if (f->variadic && f->va_words < 8)
        n += 4u * (uint32_t)(8 - f->va_words);
    save_size = (n + 15) & ~15u;
    frame = off + save_size;
}

static void saved_regs(const char *op, uint32_t top)    /* top: CFA - sp */
{
    int32_t off = (int32_t)top;
    int i;

    if (m->ir->variadic && m->ir->va_words < 8)
        off -= 4 * (8 - m->ir->va_words);
    if (m->has_calls) {
        off -= 4;
        mem(op, R_RA, R_SP, off);
    }
    for (i = 0; i < 32; i++)
        if (m->used_saved >> i & 1) {
            off -= 4;
            mem(op, i, R_SP, off);
        }
}

static void adjust_sp(int32_t by)
{
    if (by)
        add_far(R_SP, R_SP, by, R_T6);
}

static void prologue(void)
{
    uint32_t first = frame <= 2032 ? frame : save_size;
    int i;

    adjust_sp(-(int32_t)first);
    if (m->ir->variadic)
        for (i = m->ir->va_words; i < 8; i++)
            mem("sw", R_A0 + i, R_SP, (int32_t)first - 32 + 4 * i);
    saved_regs("sw", first);
    if (use_fp)
        rri("addi", R_S0, R_SP, (int32_t)first);
    adjust_sp(-(int32_t)(frame - first));
}

static void leave_frame(void)
{
    uint32_t first = frame <= 2032 ? frame : save_size;

    if (use_fp)
        rri("addi", R_SP, R_S0, -(int32_t)first);
    else
        adjust_sp((int32_t)(frame - first));
    saved_regs("lw", first);
    adjust_sp((int32_t)first);
}

/* ---- allocated registers ---------------------------------------------- */

static void spill_slot(const char *op, int r, int slot, int scratch)
{
    int base;
    int32_t off;

    frame_ref(A_SLOT, slot, 0, &base, &off);
    mem_far(op, r, base, off, scratch);
}

static void compute(struct mins *i, int rd);

static int next_save;                   /* first of m->saves not emitted yet */

static int src(int r, int scratch)      /* physical register holding r */
{
    if (r < 0)
        return R_ZERO;
    if (m->assign[r] >= 0)
        return m->assign[r];
    if (m->again[r] >= 0) {
        compute(&m->code[m->again[r]], scratch);
        return scratch;
    }
    if (m->spill[r] < 0)
        return R_ZERO;                  /* never defined */
    spill_slot("lw", scratch, m->spill[r], scratch);
    return scratch;
}

static int dst(int r)
{
    return m->assign[r] >= 0 ? m->assign[r] : R_T5;
}

static void finish(int r)               /* write a spilled result back */
{
    if (m->assign[r] < 0 && m->spill[r] >= 0)
        spill_slot("sw", R_T5, m->spill[r], R_T6);
    if (m->copy[r] >= 0)
        spill_slot("sw", m->assign[r], m->copy[r], R_T6);
}

/* First entry of m->saves for instruction 'call' or a later one. Calls that were removed
 * after allocation (unreachable code) still have their entries: those are skipped; an
 * entry of a call that is still there must never be. */
static int saves_from(int call)
{
    while (next_save < m->nsaves && m->saves[next_save].call < call) {
        if (m->code[m->saves[next_save].call].op != M_NOP)
            ice("registers saved around a call that is not where it was");
        next_save++;
    }
    return next_save;
}

/* Caller-saved registers that keep their value across the call. */
static void save_for_call(int call, int after)
{
    int k = saves_from(call);

    for (; k < m->nsaves && m->saves[k].call == call; k++)
        if (after)
            spill_slot("lw", m->saves[k].reg, m->saves[k].slot, m->saves[k].reg);
        else if (m->saves[k].store)
            spill_slot("sw", m->saves[k].reg, m->saves[k].slot, R_T6);
    if (after)
        next_save = k;
}

static void sym_access(const char *op, int val, int scratch, struct symbol *s, int32_t off)
{
    mnem("lui");
    buf_fmt(out, "%s, %%hi(", rname[scratch]);
    sym_ref(s, off);
    buf_puts(out, ")\n");
    mnem(op);
    buf_fmt(out, "%s, %%lo(", rname[val]);
    sym_ref(s, off);
    buf_fmt(out, ")(%s)\n", rname[scratch]);
    bytes += 8;
}

static void emit_mem(struct mins *i)
{
    const char *op = mname[i->op];
    int store = i->op >= M_SB, rd, base, val;
    int32_t off = i->imm;

    if (store) {
        val = src(i->rs2, R_T6);
        rd = R_T5;                      /* scratch for the address */
    } else {
        val = rd = dst(i->rd);
    }
    if (i->mode == A_IMM && i->rs1 >= FIRST_VREG && m->again[i->rs1] >= 0) {
        struct mins *a = &m->code[m->again[i->rs1]];
        if (a->op == M_LA) {            /* the offset can join the address */
            sym_access(op, val, rd, a->u.sym, (int32_t)((uint32_t)a->imm + (uint32_t)off));
            if (!store)
                finish(i->rd);
            return;
        }
    }
    switch (i->mode) {
    case A_IMM:
        base = src(i->rs1, R_T5);
        mem(op, val, base, off);
        break;
    case A_LO:
        base = src(i->rs1, R_T5);
        mnem(op);
        buf_fmt(out, "%s, %%lo(", rname[val]);
        sym_ref(i->u.sym, off);
        buf_fmt(out, ")(%s)\n", rname[base]);
        bytes += 4;
        break;
    case A_SYM:
        sym_access(op, val, rd, i->u.sym, off);
        break;
    default:
        frame_ref(i->mode, i->slot, off, &base, &off);
        mem_far(op, val, base, off, rd);
        break;
    }
    if (!store)
        finish(i->rd);
}

/* Instructions without register operands, into a given register. */
static void compute(struct mins *i, int rd)
{
    int base;
    int32_t off;

    switch (i->op) {
    case M_LI:
        li(rd, i->imm);
        break;
    case M_MV:                          /* from zero */
        if (i->rs1 != R_ZERO)
            ice("register to compute again");
        li(rd, 0);
        break;
    case M_LUI:
        mnem("lui");
        buf_fmt(out, "%s, %%hi(", rname[rd]);
        sym_ref(i->u.sym, i->imm);
        buf_puts(out, ")\n");
        bytes += 4;
        break;
    case M_LA:
        mnem("lui");
        buf_fmt(out, "%s, %%hi(", rname[rd]);
        sym_ref(i->u.sym, i->imm);
        buf_puts(out, ")\n");
        mnem("addi");
        buf_fmt(out, "%s, %s, %%lo(", rname[rd], rname[rd]);
        sym_ref(i->u.sym, i->imm);
        buf_puts(out, ")\n");
        bytes += 8;
        break;
    case M_ADDI:                        /* address in the frame */
        if (i->mode == A_IMM || i->mode == A_LO)
            ice("register to compute again");
        frame_ref(i->mode, i->slot, i->imm, &base, &off);
        add_far(rd, base, off, rd == base ? R_T6 : rd);
        break;
    default:                            /* removed, or not something without operands */
        ice("register to compute again");
    }
}

static void emit_ins(struct mins *i)
{
    static const uint8_t inverse[] = {M_BNE, M_BEQ, M_BGE, M_BLT, M_BGEU, M_BLTU};
    int rd, a, b;

    if (i->rd >= FIRST_VREG && m->again[i->rd] >= 0)
        return;                         /* computed where it is needed */
    switch (i->op) {
    case M_NOP:
        break;
    case M_ADD: case M_SUB: case M_SLL: case M_SLT: case M_SLTU: case M_XOR: case M_SRL: case M_SRA:
    case M_OR: case M_AND: case M_MUL: case M_MULHU: case M_MULH: case M_DIV: case M_DIVU: case M_REM:
    case M_REMU:
        a = src(i->rs1, R_T5);
        b = src(i->rs2, R_T6);
        rrr(mname[i->op], dst(i->rd), a, b);
        finish(i->rd);
        break;
    case M_ADDI:
        rd = dst(i->rd);
        if (i->mode == A_IMM) {
            a = src(i->rs1, R_T5);
            if (i->imm == 0)
                mv(rd, a);
            else
                rri("addi", rd, a, i->imm);
        } else {
            compute(i, rd);
        }
        finish(i->rd);
        break;
    case M_SLTI: case M_SLTIU: case M_XORI: case M_ORI: case M_ANDI: case M_SLLI: case M_SRLI:
    case M_SRAI:
        a = src(i->rs1, R_T5);
        rri(mname[i->op], dst(i->rd), a, i->imm);
        finish(i->rd);
        break;
    case M_LB: case M_LBU: case M_LH: case M_LHU: case M_LW: case M_SB: case M_SH: case M_SW:
        emit_mem(i);
        break;
    case M_LI: case M_LUI: case M_LA:
        compute(i, dst(i->rd));
        finish(i->rd);
        break;
    case M_MV:
        if (m->assign[i->rd] < 0 && m->spill[i->rd] >= 0 && i->rs1 >= 0 && m->spill[i->rd] == m->spill[i->rs1])
            break;                      /* one variable by now */
        if (m->assign[i->rd] < 0) {     /* straight to the spill slot */
            a = src(i->rs1, R_T5);
            if (m->spill[i->rd] >= 0)
                spill_slot("sw", a, m->spill[i->rd], R_T6);
        } else {
            rd = m->assign[i->rd];
            a = src(i->rs1, rd == R_SP ? R_T5 : rd);
            mv(rd, a);
            if (m->copy[i->rd] >= 0 && a != rd)
                finish(i->rd);
            else if (m->copy[i->rd] >= 0 && m->copy[i->rs1] != m->copy[i->rd])
                finish(i->rd);
        }
        break;
    case M_BEQ: case M_BNE: case M_BLT: case M_BGE: case M_BLTU: case M_BGEU:
        a = src(i->rs1, R_T5);
        b = src(i->rs2, R_T6);
        cond_branch(mname[i->op], mname[inverse[i->op - M_BEQ]], a, b, i->target);
        break;
    case M_J:
        jump(i->target);
        break;
    case M_JTAB:
        a = src(i->rs1, R_T5);
        rri("slli", R_T5, a, 2);
        mnem("lui");
        buf_fmt(out, "t6, %%hi(.LT%d_%d)\n", func_no, i->target);
        rrr("add", R_T5, R_T5, R_T6);
        mnem("lw");
        buf_fmt(out, "t5, %%lo(.LT%d_%d)(t5)\n", func_no, i->target);
        buf_puts(out, "\tjr\tt5\n");
        bytes += 12;
        break;
    case M_CALL:
        save_for_call((int)(i - m->code), 0);
        if (i->u.sym) {
            mnem("call");
            buf_puts(out, i->u.sym->asmname);
            buf_putc(out, '\n');
            bytes += 8;
        } else {
            a = src(i->rs1, R_T5);
            buf_fmt(out, "\tjalr\t%s\n", rname[a]);
            bytes += 4;
        }
        save_for_call((int)(i - m->code), 1);
        break;
    case M_TAIL:
        a = saves_from((int)(i - m->code));
        if (a < m->nsaves && m->saves[a].call == (int)(i - m->code))
            ice("tail call with registers to load back after it");
        a = i->u.sym ? 0 : src(i->rs1, R_T5);
        if (a == R_S0 || a == R_S1 || (a >= R_S2 && a <= R_S11)) {          /* the frame may take it away */
            mv(R_T5, a);
            a = R_T5;
        }
        leave_frame();
        if (!i->u.sym) {
            buf_fmt(out, "\tjr\t%s\n", rname[a]);
            bytes += 4;
        } else {
            mnem("tail");
            buf_puts(out, i->u.sym->asmname);
            buf_putc(out, '\n');
            bytes += 8;
        }
        break;
    case M_RET:
        leave_frame();
        buf_puts(out, "\tret\n");
        bytes += 4;
        break;
    case M_EBREAK:
        buf_puts(out, "\tebreak\n");
        bytes += 4;
        break;
    default:
        ice("machine instruction");
    }
}

static void emit_body(const uint8_t *targeted)
{
    int b, i;

    bytes = 0;
    next_save = 0;
    prologue();
    for (b = 0; b < m->nblocks; b++) {
        if (measuring)
            block_pos[b] = bytes;
        if (targeted[b]) {
            label("", b, ":\n");
        }
        for (i = m->blocks[b].first; i < m->blocks[b].end; i++)
            emit_ins(&m->code[i]);
    }
    saves_from(m->ncode);
}

void emit_function(struct mfunc *mf, struct buf *o)
{
    struct symbol *s = mf->ir->sym;
    uint8_t *targeted;
    size_t start;
    int i, k, ntab = 0;

    m = mf;
    out = o;
    func_no++;
    layout_frame();
    targeted = NEWN(&bemem, uint8_t, m->nblocks);
    for (i = 0; i < m->ncode; i++) {
        struct mins *c = &m->code[i];
        if (c->op == M_JTAB) {
            c->target = ntab++;
            for (k = 0; k < c->u.sw->n; k++)
                targeted[c->u.sw->cases[k].blk->id] = 1;
        } else if (c->target >= 0) {
            targeted[c->target] = 1;
        }
    }
    buf_puts(out, "\t.text\n\t.balign\t4\n");
    if (s->is_weak)
        buf_fmt(out, "\t.weak\t%s\n", s->asmname);
    else if (s->linkage == LK_EXTERN && !s->is_inline)
        buf_fmt(out, "\t.globl\t%s\n", s->asmname);
    buf_fmt(out, "\t.type\t%s, @function\n%s:\n", s->asmname, s->asmname);

    block_pos = NEWN(&bemem, uint32_t, m->nblocks);
    start = out->len;
    measuring = 1;
    emit_body(targeted);
    measuring = 0;
    if (bytes >= REACH) {               /* some branch may be too long: again, knowing where things are */
        out->len = start;
        emit_body(targeted);
    }
    buf_fmt(out, "\t.size\t%s, .-%s\n", s->asmname, s->asmname);

    if (ntab) {
        buf_puts(out, "\t.section\t.rodata\n\t.balign\t4\n");
        for (i = 0; i < m->ncode; i++) {
            struct mins *c = &m->code[i];
            if (c->op != M_JTAB)
                continue;
            buf_fmt(out, ".LT%d_%d:\n", func_no, c->target);
            for (k = 0; k < c->u.sw->n; k++) {
                mnem(".word");
                label("", c->u.sw->cases[k].blk->id, "\n");
            }
        }
    }
}

/* ---- data ------------------------------------------------------------- */

static int is_readonly(struct symbol *s)
{
    struct type *t = s->type;

    if (s->is_string)
        return 1;
    while (t->kind == TY_ARRAY)
        t = t->base;
    return (t->quals & (Q_CONST | Q_VOLATILE)) == Q_CONST;
}

static void ascii(const unsigned char *p, uint32_t n)
{
    uint32_t i;

    for (i = 0; i < n; i++) {
        unsigned c = p[i];
        if (i % 64 == 0)
            buf_puts(out, i ? "\"\n\t.ascii\t\"" : "\t.ascii\t\"");
        if (c == '"' || c == '\\') {
            buf_putc(out, '\\');
            buf_putc(out, (int)c);
        } else if (c >= 32 && c < 127) {
            buf_putc(out, (int)c);
        } else {
            buf_putc(out, '\\');
            buf_putc(out, (int)('0' + (c >> 6)));
            buf_putc(out, (int)('0' + (c >> 3 & 7)));
            buf_putc(out, (int)('0' + (c & 7)));
        }
    }
    if (n)
        buf_puts(out, "\"\n");
}

static void zeros(uint32_t n)
{
    if (n)
        buf_fmt(out, "\t.zero\t%u\n", (unsigned)n);
}

static void data_bytes(struct data *d, uint32_t size)
{
    uint32_t i = 0, len = d->len < size ? d->len : size;
    struct reloc *r = d->relocs;

    while (len > 0 && !d->bytes[len - 1] && !r)
        len--;
    if (((len + 3) & ~3u) <= (d->len < size ? d->len : size))
        len = (len + 3) & ~3u;          /* whole words read better */
    while (i < len) {
        uint32_t z = i;
        if (r && r->off == i) {
            mnem(".word");
            sym_ref(r->sym, (int32_t)r->add);
            buf_putc(out, '\n');
            i += 4;
            r = r->next;
            continue;
        }
        while (z < len && !d->bytes[z] && !(r && r->off == z))
            z++;
        if (z - i >= 8 || z == len) {
            zeros(z - i);
            i = z;
            continue;
        }
        if ((i & 3) == 0 && i + 4 <= len && !(r && r->off < i + 4)) {
            uint32_t w = (uint32_t)d->bytes[i] | (uint32_t)d->bytes[i + 1] << 8
                | (uint32_t)d->bytes[i + 2] << 16 | (uint32_t)d->bytes[i + 3] << 24;
            buf_fmt(out, "\t.word\t%u\n", (unsigned)w);
            i += 4;
        } else {
            buf_fmt(out, "\t.byte\t%u\n", (unsigned)d->bytes[i]);
            i++;
        }
    }
    if (size > i)
        zeros(size - i);
}

static void emit_object(struct symbol *s)
{
    uint32_t size = type_size(s->type) + s->extra, i;
    uint32_t align = s->is_string ? type_align(s->type) : object_align(s->type);
    int zero = 1;

    if (s->align > align)
        align = s->align;
    if (s->init) {
        zero = !s->init->relocs;
        for (i = 0; zero && i < s->init->len; i++)
            if (s->init->bytes[i])
                zero = 0;
    }
    buf_puts(out, is_readonly(s) ? "\t.section\t.rodata\n" : zero ? "\t.bss\n" : "\t.data\n");
    if (align > 1)
        buf_fmt(out, "\t.balign\t%u\n", (unsigned)align);
    if (s->is_weak)
        buf_fmt(out, "\t.weak\t%s\n", s->asmname);
    else if (s->linkage == LK_EXTERN)
        buf_fmt(out, "\t.globl\t%s\n", s->asmname);
    if (s->asmname[0] != '.')
        buf_fmt(out, "\t.type\t%s, @object\n", s->asmname);
    buf_fmt(out, "%s:\n", s->asmname);
    if (zero)
        zeros(size ? size : 1);
    else if (s->is_string && s->name == NULL && s->init->len == size && !s->init->relocs
             && s->type->base && is_charish(s->type->base))
        ascii(s->init->bytes, size);
    else
        data_bytes(s->init, size);
    if (s->asmname[0] != '.')
        buf_fmt(out, "\t.size\t%s, %u\n", s->asmname, (unsigned)size);
}

/* ---- translation unit ------------------------------------------------- */

static struct symbol **work;
static int nwork, capwork;

static void reach(struct symbol *s)
{
    if (s->referenced)
        return;
    s->referenced = 1;
    if (nwork == capwork) {
        capwork = capwork ? capwork * 2 : 256;
        work = xrealloc(work, (size_t)capwork * sizeof *work);
    }
    work[nwork++] = s;
}

static void reach_all(void)             /* from everything visible outside the file */
{
    struct symbol *s;
    struct reloc *r;
    struct block *b;
    struct ins *i;

    for (s = statics; s; s = s->all_next)
        if (s->defined && s->linkage == LK_EXTERN && !(s->kind == SYM_FUNC && s->is_inline))
            reach(s);
        else if (s->alias && s->name) {
            struct name *n = intern_s(s->alias);
            if (n->ext)
                reach(n->ext);
        }
    while (nwork > 0) {
        s = work[--nwork];
        if (s->init)
            for (r = s->init->relocs; r; r = r->next)
                reach(r->sym);
        if (s->fn)
            for (b = s->fn->blocks; b; b = b->next)
                for (i = b->first; i; i = i->next)
                    if (i->sym)
                        reach(i->sym);
    }
}

void codegen(struct ir_func *f, struct buf *o)
{
    static struct mfunc mf;

    if (f->ssa)
        optimize_late(f);
    legalize(f);
    ir_cfg(f, &bemem);
    if (opt_verify)
        ir_verify(f, "after legalisation");
    if (f->ssa)
        optimize_lowered(f);
    if (opt_dump > 1)
        ir_dump(f, o);
    isel(&mf, f);
    regalloc(&mf);
    if (opt_level > 0)
        postpass(&mf);
    emit_function(&mf, o);
    arena_reset(&bemem);
}

void emit_unit(struct buf *o)
{
    struct symbol *s;

    out = o;
    reach_all();
    for (s = statics; s; s = s->all_next)
        if (s->fn && s->referenced)
            codegen(s->fn, o);
    for (s = statics; s; s = s->all_next) {
        if (s->kind == SYM_VAR && s->defined && s->referenced)
            emit_object(s);
        if (s->alias) {
            if (s->is_weak)
                buf_fmt(o, "\t.weak\t%s\n", s->asmname);
            else
                buf_fmt(o, "\t.globl\t%s\n", s->asmname);
            buf_fmt(o, "\t.set\t%s, %s\n", s->asmname, s->alias);
        }
    }
}
