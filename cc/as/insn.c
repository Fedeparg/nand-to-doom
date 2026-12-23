/* Instructions and pseudo-instructions. */
#include <ctype.h>

#include "nas.h"

/* auipc sites seen with %pcrel_hi, for resolving a matching %pcrel_lo here. */
struct hirec {
    int sec;
    uint32_t off;
    int resolved;
    uint32_t value;
};

static struct hirec *hi_cur, *hi_prev;
static int nhi_cur, nhi_prev, caphi_cur, caphi_prev;

void reset_hi_records(void)
{
    struct hirec *t = hi_prev;
    int c = caphi_prev;
    hi_prev = hi_cur;
    nhi_prev = nhi_cur;
    caphi_prev = caphi_cur;
    hi_cur = t;
    caphi_cur = c;
    nhi_cur = 0;
}

static void add_hi(uint32_t off, int resolved, uint32_t value)
{
    VEC_PUSH(hi_cur, nhi_cur, caphi_cur);
    hi_cur[nhi_cur].sec = cur_index;
    hi_cur[nhi_cur].off = off;
    hi_cur[nhi_cur].resolved = resolved;
    hi_cur[nhi_cur].value = value;
    nhi_cur++;
}

static const struct hirec *find_hi(int sec, uint32_t off)
{
    int i;
    for (i = 0; i < nhi_prev; i++)
        if (hi_prev[i].sec == sec && hi_prev[i].off == off)
            return &hi_prev[i];
    return 0;
}

static int reg(const char *s, int *r)
{
    *r = find_reg(s);
    if (*r < 0) {
        error("expected a register", s);
        *r = 0;
        return 0;
    }
    return 1;
}

#define REG(s, r)        \
    do {                 \
        if (!reg(s, &r)) \
            return 1;    \
    } while (0)

/* An immediate operand, possibly wrapped in %hi() and friends. */
static int parse_imm(const char *s, enum mod *mod, struct value *v)
{
    static const struct {
        const char *name;
        enum mod mod;
    } mods[] = {{"%pcrel_hi", M_PCREL_HI}, {"%pcrel_lo", M_PCREL_LO},
                {"%hi", M_HI}, {"%lo", M_LO}};
    int i;

    *mod = M_NONE;
    if (*s == '%') {
        for (i = 0; i < 4; i++) {
            size_t n = strlen(mods[i].name);
            if (!strncmp(s, mods[i].name, n)) {
                const char *p = s + n;
                size_t len;
                while (*p == ' ')
                    p++;
                len = strlen(p);
                if (len < 2 || p[0] != '(' || p[len - 1] != ')')
                    break;
                *mod = mods[i].mod;
                return parse_whole_expr(p, v);
            }
        }
        error("bad relocation operator", s);
        return 0;
    }
    return parse_whole_expr(s, v);
}

/* Is a pc-relative reference to v resolved by the assembler? Like GNU as: only
 * for local labels (.L, numeric, ".") in the current section. */
static int resolvable(const struct value *v)
{
    return v->add && !v->sub && v->add->sec == cur_index && v->add->local_label &&
           v->add->bind != STB_GLOBAL && v->add->bind != STB_WEAK;
}

static int symbolic(const struct value *v)
{
    if (v->add && !v->sub)
        return 1;
    if (final_pass)
        error("expression cannot be relocated", 0);
    return 0;
}

/* Place a 12-bit immediate (I or S form) into word, adding any relocation. */
static int imm12(const char *s, uint32_t *word, int store)
{
    enum mod mod;
    struct value v;
    uint32_t imm = 0;

    if (!*s)
        v.num = 0, mod = M_NONE, v.add = v.sub = 0, v.forward = 0;
    else if (!parse_imm(s, &mod, &v))
        return 0;

    switch (mod) {
    case M_NONE:
        if (!is_const(&v)) {
            if (v.forward && !final_pass)
                break;
            error("immediate must be a constant", s);
            return 0;
        }
        if ((v.num < -2048 || v.num > 2047) && (final_pass || !v.forward)) {
            error("immediate out of range", s);
            return 0;
        }
        imm = (uint32_t)v.num;
        break;
    case M_LO:
        if (is_const(&v))
            imm = (uint32_t)v.num;
        else if (symbolic(&v))
            add_reloc(cur->size, store ? R_RISCV_LO12_S : R_RISCV_LO12_I, v.add,
                      (uint32_t)v.num);
        break;
    case M_PCREL_LO:
        if (!symbolic(&v))
            break;
        {
            /* An addend moves the target, not the place of the auipc. */
            const struct hirec *h = v.add->sec >= 0 ?
                find_hi(v.add->sec, v.add->value) : 0;
            if (h && h->resolved && v.add->sec == cur_index) {
                imm = h->value + (uint32_t)v.num;
                if (final_pass && hi20(imm) != hi20(h->value))
                    error("%pcrel_lo addend does not fit its %pcrel_hi", s);
            } else
                add_reloc(cur->size, store ? R_RISCV_PCREL_LO12_S : R_RISCV_PCREL_LO12_I,
                          v.add, (uint32_t)v.num);
        }
        break;
    default:
        error("%hi cannot be used here", s);
        return 0;
    }
    *word |= store ? enc_s(imm) : enc_i(imm);
    return 1;
}

/* Split "imm(reg)"; returns the register or -1, truncating s to the immediate. */
static int mem_base(char *s)
{
    size_t n = strlen(s);
    char *open, *end;
    char name[8];
    int r;

    if (n < 3 || s[n - 1] != ')')
        return -1;
    open = strrchr(s, '(');
    if (!open)
        return -1;
    end = s + n - 1;
    {
        const char *a = open + 1, *b = end;
        while (a < b && isspace((unsigned char)*a))
            a++;
        while (b > a && isspace((unsigned char)b[-1]))
            b--;
        if (b - a >= (long)sizeof name)
            return -1;
        memcpy(name, a, (size_t)(b - a));
        name[b - a] = '\0';
    }
    r = find_reg(name);
    if (r < 0)
        return -1;
    while (open > s && isspace((unsigned char)open[-1]))
        open--;
    *open = '\0';
    return r;
}

static uint32_t rd_(int r) { return (uint32_t)r << 7; }
static uint32_t rs1_(int r) { return (uint32_t)r << 15; }
static uint32_t rs2_(int r) { return (uint32_t)r << 20; }

static void check_range(int64_t off, int64_t limit, const char *what)
{
    if (final_pass && (off < -limit || off >= limit || (off & 1)))
        error("target out of range or misaligned", what);
}

/* jal rd, target */
static void emit_jal(int rd, const struct value *v)
{
    uint32_t w = 0x6f | rd_(rd);
    if (resolvable(v)) {
        int64_t off = (int64_t)v->add->value + v->num - (int64_t)cur->size;
        check_range(off, 1 << 20, v->add->name);
        w |= enc_j((uint32_t)off);
    } else if (symbolic(v)) {
        add_reloc(cur->size, R_RISCV_JAL, v->add, (uint32_t)v->num);
    }
    emit32(w);
}

static void emit_branch(uint32_t match, int rs1, int rs2, const char *target)
{
    struct value v;
    uint32_t w = match | rs1_(rs1) | rs2_(rs2);

    if (!parse_whole_expr(target, &v))
        return;
    if (pass > 1 && !stmt->grow) {
        /* A weak target may be overridden, so it counts as far (like GNU as). */
        int far = !v.add || v.sub || v.add->sec != cur_index || v.add->bind == STB_WEAK;
        if (!far) {
            int64_t off = (int64_t)v.add->value + v.num - (int64_t)cur->size;
            far = off < -4096 || off >= 4096;
        }
        if (far) {
            stmt->grow = 1;
            changed = 1;
        }
    }
    if (stmt->grow) {
        /* Inverted condition over an unconditional jump. */
        emit32((w ^ 0x1000) | enc_b(8));
        emit_jal(0, &v);
        return;
    }
    if (resolvable(&v))
        w |= enc_b((uint32_t)((int64_t)v.add->value + v.num - (int64_t)cur->size));
    else if (symbolic(&v))
        add_reloc(cur->size, R_RISCV_BRANCH, v.add, (uint32_t)v.num);
    emit32(w);
}

/* auipc hi + second instruction with the low part (la, loads and stores of symbols). */
static void emit_pcrel_pair(int hireg, const struct value *v, uint32_t second, int store)
{
    uint32_t at = cur->size;
    if (resolvable(v)) {
        uint32_t off = v->add->value + (uint32_t)v->num - at;
        add_hi(at, 1, off);
        emit32(0x17 | rd_(hireg) | hi20(off));
        emit32(second | (store ? enc_s(off) : enc_i(off)));
    } else if (symbolic(v)) {
        struct sym *label = sym_anon();
        sym_define(label, cur_index, at);
        add_hi(at, 0, 0);
        add_reloc(at, R_RISCV_PCREL_HI20, v->add, (uint32_t)v->num);
        emit32(0x17 | rd_(hireg));
        add_reloc(cur->size, store ? R_RISCV_PCREL_LO12_S : R_RISCV_PCREL_LO12_I, label, 0);
        emit32(second);
    }
}

static void emit_call(int link, int scratch, const char *target)
{
    struct value v;
    char *t = xstrdup(target);
    size_t n = strlen(t);
    if (n > 4 && !strcmp(t + n - 4, "@plt"))
        t[n - 4] = '\0';
    if (parse_whole_expr(t, &v) && symbolic(&v)) {
        add_reloc(cur->size, R_RISCV_CALL_PLT, v.add, (uint32_t)v.num);
        emit32(0x17 | rd_(scratch));
        emit32(0x67 | rd_(link) | rs1_(scratch));
    }
    free(t);
}

static void emit_li(int rd, const struct value *v)
{
    uint32_t n, hi;
    if (v->forward || !is_const(v)) {
        error("li needs a constant defined before use", 0);
        return;
    }
    if (v->num < -(int64_t)0x80000000u || v->num > (int64_t)0xffffffffu) {
        error("li value does not fit in 32 bits", 0);
        return;
    }
    n = (uint32_t)v->num;
    if (n + 0x800u < 0x1000u) {
        emit32(0x13 | rd_(rd) | enc_i(n));
        return;
    }
    hi = hi20(n);
    emit32(0x37 | rd_(rd) | hi);
    if (n != hi)
        emit32(0x13 | rd_(rd) | rs1_(rd) | enc_i(n - hi));
}

static int csr_operand(const char *s, uint32_t *num)
{
    int n = find_csr(s);
    struct value v;
    if (n < 0) {
        if (!parse_whole_expr(s, &v))
            return 0;
        if (!is_const(&v) || v.num < 0 || v.num > 0xfff) {
            error("unknown CSR", s);
            return 0;
        }
        n = (int)v.num;
    }
    *num = (uint32_t)n << 20;
    return 1;
}

/* csrr[wsc]: the source may be a register or a 5-bit immediate. */
static void emit_csr(uint32_t match, int rd, const char *csr, const char *src)
{
    uint32_t c;
    int r = find_reg(src);
    struct value v;

    if (!csr_operand(csr, &c))
        return;
    if (r < 0) {
        if (!parse_whole_expr(src, &v))
            return;
        if (!is_const(&v) || v.num < 0 || v.num > 31) {
            error("CSR immediate must be 0..31", src);
            return;
        }
        r = (int)v.num;
        match |= 0x4000;
    } else if (match & 0x4000) {
        error("expected an immediate", src);
        return;
    }
    emit32(match | rd_(rd) | c | rs1_(r));
}

static int fence_set(const char *s, uint32_t *bits)
{
    const char *all = "iorw", *p;
    *bits = 0;
    if (!strcmp(s, "0"))
        return 1;
    for (p = s; *p; p++) {
        const char *q = strchr(all, *p);
        if (!q) {
            error("bad fence operand", s);
            return 0;
        }
        *bits |= 8u >> (q - all);
    }
    return 1;
}

static int want(int nargs, int n)
{
    if (nargs != n) {
        error("wrong number of operands", stmt->op);
        return 0;
    }
    return 1;
}

#define WANT(n)             \
    do {                    \
        if (!want(na, n))   \
            return 1;       \
    } while (0)

/* rd, rs register pseudo-instructions of the form: op rd, [x0|rs], [rs|imm]. */
struct unary {
    const char *name;
    uint32_t match;
    int rs_field;   /* 1: operand is rs1, 2: operand is rs2 */
};

static const struct unary unaries[] = {
    {"mv", 0x00000013, 1},   {"not", 0xfff04013, 1}, {"neg", 0x40000033, 2},
    {"seqz", 0x00103013, 1}, {"snez", 0x00003033, 2}, {"sltz", 0x00002033, 1},
    {"sgtz", 0x00002033, 2}, {"zext.b", 0x0ff07013, 1},
};

static int pseudo(const char *op, char **a, int na)
{
    int rd, rs, i;
    struct value v;
    static const struct {
        const char *name;
        uint32_t match;
        int zero_first;
    } bz[] = {{"beqz", 0x0063, 0}, {"bnez", 0x1063, 0}, {"bltz", 0x4063, 0},
              {"bgez", 0x5063, 0}, {"blez", 0x5063, 1}, {"bgtz", 0x4063, 1}};
    static const struct {
        const char *name;
        uint32_t match;
    } brev[] = {{"bgt", 0x4063}, {"ble", 0x5063}, {"bgtu", 0x6063}, {"bleu", 0x7063}};
    static const struct {
        const char *name;
        uint32_t match;
    } rdc[] = {{"rdcycle", 0xc00}, {"rdtime", 0xc01}, {"rdinstret", 0xc02},
               {"rdcycleh", 0xc80}, {"rdtimeh", 0xc81}, {"rdinstreth", 0xc82}};

    for (i = 0; i < (int)(sizeof unaries / sizeof unaries[0]); i++)
        if (!strcmp(op, unaries[i].name)) {
            WANT(2);
            REG(a[0], rd);
            REG(a[1], rs);
            emit32(unaries[i].match | rd_(rd) | (unaries[i].rs_field == 1 ? rs1_(rs) : rs2_(rs)));
            return 1;
        }
    for (i = 0; i < 6; i++)
        if (!strcmp(op, bz[i].name)) {
            WANT(2);
            REG(a[0], rs);
            emit_branch(bz[i].match, bz[i].zero_first ? 0 : rs, bz[i].zero_first ? rs : 0, a[1]);
            return 1;
        }
    for (i = 0; i < 4; i++)
        if (!strcmp(op, brev[i].name)) {
            WANT(3);
            REG(a[0], rd);
            REG(a[1], rs);
            emit_branch(brev[i].match, rs, rd, a[2]);
            return 1;
        }
    for (i = 0; i < 6; i++)
        if (!strcmp(op, rdc[i].name)) {
            WANT(1);
            REG(a[0], rd);
            emit32(0x2073 | rd_(rd) | (rdc[i].match << 20));
            return 1;
        }
    if (!strcmp(op, "sext.b") || !strcmp(op, "sext.h") || !strcmp(op, "zext.h")) {
        uint32_t sh = op[5] == 'b' ? 24 : 16;
        WANT(2);
        REG(a[0], rd);
        REG(a[1], rs);
        emit32(0x1013 | rd_(rd) | rs1_(rs) | (sh << 20));
        emit32((op[0] == 's' ? 0x40005013u : 0x5013u) | rd_(rd) | rs1_(rd) | (sh << 20));
        return 1;
    }
    if (!strcmp(op, "sgt") || !strcmp(op, "sgtu")) {
        int rt;
        WANT(3);
        REG(a[0], rd);
        REG(a[1], rs);
        REG(a[2], rt);
        emit32((op[3] ? 0x3033u : 0x2033u) | rd_(rd) | rs1_(rt) | rs2_(rs));
        return 1;
    }
    if (!strcmp(op, "nop")) {
        WANT(0);
        emit32(0x13);
    } else if (!strcmp(op, "ret")) {
        WANT(0);
        emit32(0x00008067);
    } else if (!strcmp(op, "li")) {
        WANT(2);
        REG(a[0], rd);
        if (parse_whole_expr(a[1], &v))
            emit_li(rd, &v);
    } else if (!strcmp(op, "la") || !strcmp(op, "lla")) {
        WANT(2);
        REG(a[0], rd);
        if (parse_whole_expr(a[1], &v)) {
            if (is_const(&v) && !v.forward)
                emit_li(rd, &v);
            else
                emit_pcrel_pair(rd, &v, 0x13 | rd_(rd) | rs1_(rd), 0);
        }
    } else if (!strcmp(op, "j")) {
        WANT(1);
        if (parse_whole_expr(a[0], &v))
            emit_jal(0, &v);
    } else if (!strcmp(op, "jr")) {
        int base;
        if (na == 2) {
            uint32_t w = 0x67;
            REG(a[0], rs);
            if (imm12(a[1], &w, 0))
                emit32(w | rs1_(rs));
        } else {
            uint32_t w = 0x67;
            WANT(1);
            base = mem_base(a[0]);
            if (base < 0) {
                REG(a[0], base);
                emit32(w | rs1_(base));
            } else if (imm12(a[0], &w, 0)) {
                emit32(w | rs1_(base));
            }
        }
    } else if (!strcmp(op, "call")) {
        rd = 1;
        if (na == 2) {
            REG(a[0], rd);
        } else {
            WANT(1);
        }
        emit_call(rd, na == 2 ? 6 : 1, a[na - 1]);  /* GNU as: t1 if rd is given */
    } else if (!strcmp(op, "tail")) {
        WANT(1);
        emit_call(0, 6, a[0]);
    } else if (!strcmp(op, "jump")) {
        WANT(2);
        REG(a[1], rd);
        emit_call(0, rd, a[0]);
    } else if (!strcmp(op, "csrr")) {
        WANT(2);
        REG(a[0], rd);
        emit_csr(0x2073, rd, a[1], "x0");
    } else if (!strcmp(op, "csrw") || !strcmp(op, "csrs") || !strcmp(op, "csrc")) {
        WANT(2);
        emit_csr(op[3] == 'w' ? 0x1073 : op[3] == 's' ? 0x2073 : 0x3073, 0, a[0], a[1]);
    } else if (!strcmp(op, "csrwi") || !strcmp(op, "csrsi") || !strcmp(op, "csrci")) {
        WANT(2);
        emit_csr(op[3] == 'w' ? 0x5073 : op[3] == 's' ? 0x6073 : 0x7073, 0, a[0], a[1]);
    } else {
        return 0;
    }
    return 1;
}

int assemble_insn(const char *op, char **a, int na)
{
    const struct insn *in;
    int rd, rs1, rs2, base;
    uint32_t w, aqrl = 0;
    struct value v;
    enum mod mod;
    char name[16];
    size_t n = strlen(op);

    if (pseudo(op, a, na))
        return 1;

    in = find_insn(op);
    if (!in && n < sizeof name) {
        /* Ordering suffixes of the atomics. */
        strcpy(name, op);
        if (n > 5 && !strcmp(name + n - 5, ".aqrl"))
            aqrl = 3u << 25, name[n - 5] = '\0';
        else if (n > 3 && !strcmp(name + n - 3, ".aq"))
            aqrl = 2u << 25, name[n - 3] = '\0';
        else if (n > 3 && !strcmp(name + n - 3, ".rl"))
            aqrl = 1u << 25, name[n - 3] = '\0';
        if (aqrl) {
            in = find_insn(name);
            if (in && in->fmt != F_AMO && in->fmt != F_LR)
                in = 0;
        }
    }
    if (!in)
        return 0;
    w = in->match | aqrl;

    switch (in->fmt) {
    case F_R:
        WANT(3);
        REG(a[0], rd);
        REG(a[1], rs1);
        if (find_reg(a[2]) < 0) {
            /* "add a0, a1, 5" means addi. */
            static const char *const imm_forms[][2] = {
                {"add", "addi"}, {"slt", "slti"}, {"sltu", "sltiu"}, {"xor", "xori"},
                {"or", "ori"}, {"and", "andi"}, {"sll", "slli"}, {"srl", "srli"},
                {"sra", "srai"}};
            int i;
            for (i = 0; i < 9; i++)
                if (!strcmp(op, imm_forms[i][0]))
                    return assemble_insn(imm_forms[i][1], a, na);
        }
        REG(a[2], rs2);
        emit32(w | rd_(rd) | rs1_(rs1) | rs2_(rs2));
        break;
    case F_I:
        WANT(3);
        REG(a[0], rd);
        REG(a[1], rs1);
        w |= rd_(rd) | rs1_(rs1);
        if (imm12(a[2], &w, 0))
            emit32(w);
        break;
    case F_SHIFT:
        WANT(3);
        REG(a[0], rd);
        REG(a[1], rs1);
        if (!parse_whole_expr(a[2], &v))
            break;
        if (!is_const(&v) || v.num < 0 || v.num > 31) {
            error("shift amount must be 0..31", a[2]);
            break;
        }
        emit32(w | rd_(rd) | rs1_(rs1) | ((uint32_t)v.num << 20));
        break;
    case F_LOAD:
        if (na == 3) {
            error("wrong number of operands", op);
            break;
        }
        WANT(2);
        REG(a[0], rd);
        base = mem_base(a[1]);
        if (base < 0) {
            if (a[1][0] != '%') {
                if (!parse_whole_expr(a[1], &v))
                    break;
                if (!is_const(&v) || v.forward) {
                    emit_pcrel_pair(rd, &v, w | rd_(rd) | rs1_(rd), 0);
                    break;
                }
                error("memory operand needs a base register", a[1]);
                break;
            }
            base = 0;
        }
        w |= rd_(rd) | rs1_(base);
        if (imm12(a[1], &w, 0))
            emit32(w);
        break;
    case F_STORE:
        REG(a[0], rs2);
        w |= rs2_(rs2);
        if (na == 3) {
            /* sw rs, symbol, tmp */
            REG(a[2], rd);
            if (parse_whole_expr(a[1], &v))
                emit_pcrel_pair(rd, &v, w | rs1_(rd), 1);
            break;
        }
        WANT(2);
        base = mem_base(a[1]);
        if (base < 0) {
            if (a[1][0] != '%') {
                if (!parse_whole_expr(a[1], &v))
                    break;
                if (!is_const(&v) || v.forward) {
                    error("store to a symbol needs a temporary register", a[1]);
                    break;
                }
                error("memory operand needs a base register", a[1]);
                break;
            }
            base = 0;
        }
        w |= rs1_(base);
        if (imm12(a[1], &w, 1))
            emit32(w);
        break;
    case F_BRANCH:
        WANT(3);
        REG(a[0], rs1);
        REG(a[1], rs2);
        emit_branch(w, rs1, rs2, a[2]);
        break;
    case F_U:
        WANT(2);
        REG(a[0], rd);
        w |= rd_(rd);
        if (!parse_imm(a[1], &mod, &v))
            break;
        if (mod == M_NONE) {
            if (!is_const(&v) || v.num < 0 || v.num > 0xfffff) {
                error("upper immediate must be 0..0xfffff", a[1]);
                break;
            }
            w |= (uint32_t)v.num << 12;
        } else if (mod == M_HI) {
            if (is_const(&v))
                w |= hi20((uint32_t)v.num);
            else if (symbolic(&v))
                add_reloc(cur->size, R_RISCV_HI20, v.add, (uint32_t)v.num);
        } else if (mod == M_PCREL_HI && symbolic(&v)) {
            if (resolvable(&v)) {
                uint32_t off = v.add->value + (uint32_t)v.num - cur->size;
                add_hi(cur->size, 1, off);
                w |= hi20(off);
            } else {
                add_hi(cur->size, 0, 0);
                add_reloc(cur->size, R_RISCV_PCREL_HI20, v.add, (uint32_t)v.num);
            }
        } else if (mod != M_PCREL_HI) {
            error("%lo cannot be used here", a[1]);
            break;
        }
        emit32(w);
        break;
    case F_JAL:
        rd = 1;
        if (na == 2)
            REG(a[0], rd);
        else
            WANT(1);
        if (parse_whole_expr(a[na - 1], &v))
            emit_jal(rd, &v);
        break;
    case F_JALR:
        rd = 1;
        if (na == 1) {
            base = mem_base(a[0]);
            if (base < 0) {
                REG(a[0], base);
                emit32(w | rd_(1) | rs1_(base));
                break;
            }
            w |= rd_(1) | rs1_(base);
            if (imm12(a[0], &w, 0))
                emit32(w);
        } else if (na == 2) {
            REG(a[0], rd);
            base = mem_base(a[1]);
            if (base < 0) {
                REG(a[1], base);
                emit32(w | rd_(rd) | rs1_(base));
                break;
            }
            w |= rd_(rd) | rs1_(base);
            if (imm12(a[1], &w, 0))
                emit32(w);
        } else {
            WANT(3);
            REG(a[0], rd);
            REG(a[1], base);
            w |= rd_(rd) | rs1_(base);
            if (imm12(a[2], &w, 0))
                emit32(w);
        }
        break;
    case F_AMO:
    case F_LR:
        WANT(in->fmt == F_AMO ? 3 : 2);
        REG(a[0], rd);
        rs2 = 0;
        if (in->fmt == F_AMO)
            REG(a[1], rs2);
        base = mem_base(a[na - 1]);
        if (base < 0 || (*a[na - 1] && strcmp(a[na - 1], "0"))) {
            error("expected (register)", 0);
            break;
        }
        emit32(w | rd_(rd) | rs1_(base) | rs2_(rs2));
        break;
    case F_CSR:
    case F_CSRI:
        WANT(3);
        REG(a[0], rd);
        emit_csr(w, rd, a[1], a[2]);
        break;
    case F_NONE:
        WANT(0);
        emit32(w);
        break;
    case F_FENCE: {
        uint32_t pred = 15, succ = 15;
        if (na) {
            WANT(2);
            if (!fence_set(a[0], &pred) || !fence_set(a[1], &succ))
                break;
        }
        emit32(w | (pred << 24) | (succ << 20));
        break;
    }
    case F_SFENCE:
        rs1 = rs2 = 0;
        if (na > 2) {
            WANT(2);
        }
        if (na > 0)
            REG(a[0], rs1);
        if (na > 1)
            REG(a[1], rs2);
        emit32(w | rs1_(rs1) | rs2_(rs2));
        break;
    }
    return 1;
}
