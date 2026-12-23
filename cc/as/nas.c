/* nas: RV32IMA assembler producing ELF32 relocatable objects.
 *
 * The source is split into statements once; the statement list is then assembled
 * repeatedly until label values and branch sizes are stable, and once more to
 * report errors and produce the output. */
#include <ctype.h>

#include "nas.h"

int pass, final_pass, changed;
struct section *cur;
int cur_index;
struct stmt *stmt;

static const char *input_name;
static char *source_name;
static int nerrors;

static struct section **secs;
static int nsecs, capsecs;
static int prev_index;
static int *secstack;
static int nstack, capstack;

#define HASH 4096
static struct sym *hashtab[HASH];
static struct sym **syms;
static int nsyms, capsyms;

static struct stmt *stmts;
static int nstmts, capstmts;

struct lcomm {
    struct sym *s;
    uint32_t size, align;
};
static struct lcomm *lcomms;
static int nlcomms, caplcomms;

void error(const char *msg, const char *detail)
{
    fprintf(stderr, "%s:%d: error: %s", input_name, stmt ? stmt->line : 0, msg);
    if (detail)
        fprintf(stderr, ": %s", detail);
    fputc('\n', stderr);
    if (++nerrors >= 20)
        exit(1);
}

/* ---- symbols ---- */

static unsigned hash_name(const char *s)
{
    unsigned h = 5381;
    while (*s)
        h = h * 33 + (unsigned char)*s++;
    return h % HASH;
}

struct sym *sym_get(const char *name)
{
    unsigned h = hash_name(name);
    struct sym *s;
    for (s = hashtab[h]; s; s = s->next)
        if (!strcmp(s->name, name))
            return s;
    s = xmalloc(sizeof *s);
    s->name = xstrdup(name);
    s->sec = SEC_UNDEF;
    s->bind = BIND_UNSET;
    s->local_label = (name[0] == '.' && name[1] == 'L') || name[0] == '\001';
    s->next = hashtab[h];
    hashtab[h] = s;
    VEC_PUSH(syms, nsyms, capsyms);
    syms[nsyms++] = s;
    return s;
}

static int ndots, nanons;

static struct sym *sym_pooled(const char *prefix, int n)
{
    char name[32];
    sprintf(name, "%s%d", prefix, n);
    return sym_get(name);
}

/* "." : a fresh label at the current position. */
struct sym *sym_dot(void)
{
    struct sym *s = sym_pooled(".Ldot\001", ndots++);
    sym_define(s, cur_index, cur->size);
    return s;
}

/* Label for the auipc of a pc-relative pair made by a pseudo-instruction. */
struct sym *sym_anon(void)
{
    return sym_pooled(".Lpcrel_hi\001", nanons++);
}

struct numlabel {
    char *digits;
    int count;       /* definitions seen in this pass */
};
static struct numlabel *nums;
static int nnums, capnums;

static struct numlabel *numlabel(const char *digits)
{
    int i;
    for (i = 0; i < nnums; i++)
        if (!strcmp(nums[i].digits, digits))
            return &nums[i];
    VEC_PUSH(nums, nnums, capnums);
    nums[nnums].digits = xstrdup(digits);
    nums[nnums].count = 0;
    return &nums[nnums++];
}

static struct sym *numeric_instance(const char *digits, int k)
{
    char name[48];
    sprintf(name, "\001%.20s.%d", digits, k);
    return sym_get(name);
}

struct sym *sym_numeric(const char *digits, int forward)
{
    struct numlabel *n = numlabel(digits);
    struct sym *s;
    if (!forward)
        return n->count ? numeric_instance(digits, n->count) : 0;
    s = numeric_instance(digits, n->count + 1);
    if (final_pass && s->sec == SEC_UNDEF)
        return 0;
    return s;
}

void sym_define(struct sym *s, int sec, uint32_t value)
{
    if (s->sec != sec || s->value != value)
        changed = 1;
    s->sec = sec;
    s->value = value;
    s->def_pass = pass;
}

/* ---- sections ---- */

void emit_bytes(const void *p, uint32_t n)
{
    if (cur->type == SHT_NOBITS) {
        const unsigned char *b = p;
        uint32_t i;
        for (i = 0; i < n; i++)
            if (b[i]) {
                error("non-zero data in a bss section", 0);
                break;
            }
    } else {
        buf_add(&cur->data, p, n);
    }
    cur->size += n;
}

void emit_fill(uint32_t n, unsigned byte)
{
    if (n > 0x4000000u) {
        error("section too large", 0);
        return;
    }
    if (!n)
        return;
    if (cur->type == SHT_NOBITS) {
        if (byte)
            error("non-zero data in a bss section", 0);
    } else {
        buf_add(&cur->data, 0, n);
        memset(cur->data.p + cur->data.len - n, (int)byte, n);
    }
    cur->size += n;
}

void emit32(uint32_t w)
{
    unsigned char b[4];
    if (cur->type == SHT_NOBITS) {
        error("instruction in a bss section", 0);
        return;
    }
    if (cur->align < 4)
        cur->align = 4;
    put32(b, w);
    emit_bytes(b, 4);
}

void add_reloc(uint32_t off, int type, struct sym *s, uint32_t addend)
{
    VEC_PUSH(cur->rel, cur->nrel, cur->caprel);
    cur->rel[cur->nrel].off = off;
    cur->rel[cur->nrel].type = type;
    cur->rel[cur->nrel].sym = s;
    cur->rel[cur->nrel].addend = addend;
    cur->nrel++;
    s->used = 1;
}

static int starts(const char *s, const char *prefix)
{
    size_t n = strlen(prefix);
    return !strncmp(s, prefix, n) && (!s[n] || s[n] == '.');
}

static void default_attrs(const char *name, uint32_t *type, uint32_t *flags)
{
    *type = SHT_PROGBITS;
    *flags = 0;
    if (starts(name, ".text") || starts(name, ".init") || starts(name, ".fini"))
        *flags = SHF_ALLOC | SHF_EXECINSTR;
    else if (starts(name, ".data") || starts(name, ".sdata"))
        *flags = SHF_ALLOC | SHF_WRITE;
    else if (starts(name, ".bss") || starts(name, ".sbss"))
        *type = SHT_NOBITS, *flags = SHF_ALLOC | SHF_WRITE;
    else if (starts(name, ".rodata") || starts(name, ".srodata"))
        *flags = SHF_ALLOC;
    else if (starts(name, ".init_array"))
        *type = SHT_INIT_ARRAY, *flags = SHF_ALLOC | SHF_WRITE;
    else if (starts(name, ".fini_array"))
        *type = SHT_FINI_ARRAY, *flags = SHF_ALLOC | SHF_WRITE;
    else if (starts(name, ".preinit_array"))
        *type = SHT_PREINIT_ARRAY, *flags = SHF_ALLOC | SHF_WRITE;
}

static int find_section(const char *name)
{
    int i;
    for (i = 0; i < nsecs; i++)
        if (!strcmp(secs[i]->name, name))
            return i;
    return -1;
}

static int make_section(const char *name, uint32_t type, uint32_t flags, uint32_t entsize)
{
    struct section *s = xmalloc(sizeof *s);
    s->name = xstrdup(name);
    s->type = type;
    s->flags = flags;
    s->entsize = entsize;
    s->align = 1;
    VEC_PUSH(secs, nsecs, capsecs);
    secs[nsecs] = s;
    return nsecs++;
}

static void switch_to(int i)
{
    prev_index = cur_index;
    cur_index = i;
    cur = secs[i];
}

static void named_section(const char *name)
{
    int i = find_section(name);
    if (i < 0) {
        uint32_t type, flags;
        default_attrs(name, &type, &flags);
        i = make_section(name, type, flags, 0);
    }
    switch_to(i);
}

/* ---- operand splitting and strings ---- */

/* Find the end of a quoted string or character constant starting at p. */
static const char *skip_quoted(const char *p)
{
    char q = *p++;
    if (q == '\'') {
        if (*p == '\\' && p[1])
            p++;
        if (*p)
            p++;
        return *p == '\'' ? p + 1 : p;
    }
    while (*p && *p != q) {
        if (*p == '\\' && p[1])
            p++;
        p++;
    }
    return *p ? p + 1 : p;
}

int split_args(char *s, char **out, int max)
{
    int n = 0, depth = 0;
    char *p = s, *start;

    while (isspace((unsigned char)*p))
        p++;
    if (!*p)
        return 0;
    start = p;
    for (;;) {
        if (*p == '"' || *p == '\'') {
            p = (char *)skip_quoted(p);
            continue;
        }
        if (*p == '(')
            depth++;
        else if (*p == ')')
            depth--;
        if (!*p || (*p == ',' && !depth)) {
            char c = *p, *e = p;
            while (e > start && isspace((unsigned char)e[-1]))
                e--;
            *e = '\0';
            if (n < max)
                out[n] = start;
            if (n <= max)
                n++;
            if (!c)
                return n;
            p++;
            while (isspace((unsigned char)*p))
                p++;
            start = p;
            continue;
        }
        p++;
    }
}

/* Decode a quoted string into b; returns 0 if malformed. */
static int decode_string(const char *s, struct buf *b)
{
    if (*s++ != '"')
        return 0;
    while (*s && *s != '"') {
        unsigned c = (unsigned char)*s++;
        if (c == '\\') {
            c = (unsigned char)*s++;
            if (c >= '0' && c <= '7') {
                unsigned v = c - '0';
                int k;
                for (k = 0; k < 2 && *s >= '0' && *s <= '7'; k++)
                    v = v * 8 + (unsigned)(*s++ - '0');
                c = v;
            } else if (c == 'x' || c == 'X') {
                unsigned v = 0;
                while (isxdigit((unsigned char)*s)) {
                    int d = tolower((unsigned char)*s++);
                    v = v * 16 + (unsigned)(d <= '9' ? d - '0' : d - 'a' + 10);
                }
                c = v;
            } else if (c == 'n') {
                c = '\n';
            } else if (c == 't') {
                c = '\t';
            } else if (c == 'r') {
                c = '\r';
            } else if (c == 'b') {
                c = '\b';
            } else if (c == 'f') {
                c = '\f';
            } else if (!c) {
                return 0;
            }
        }
        buf_byte(b, c);
    }
    return s[0] == '"' && !s[1];
}

/* ---- directives ---- */

static int const_arg(const char *s, int64_t *out)
{
    struct value v;
    if (!parse_whole_expr(s, &v))
        return 0;
    if (!is_const(&v) || v.forward) {
        error("expected a constant", s);
        return 0;
    }
    *out = v.num;
    return 1;
}

static void align_to(uint32_t a, int have_fill, unsigned fill, int64_t max)
{
    uint32_t pad;
    if (a > cur->align)
        cur->align = a;
    pad = (a - cur->size % a) % a;
    if (max >= 0 && (int64_t)pad > max)
        return;
    if (!have_fill && (cur->flags & SHF_EXECINSTR)) {
        /* Zeros up to 2 bytes, c.nop up to 4, then nops. */
        if (pad & 1)
            emit_fill(1, 0), pad--;
        if (pad && (cur->size & 2)) {
            unsigned char cnop[2] = {1, 0};
            emit_bytes(cnop, 2);
            pad -= 2;
        }
        while (pad >= 4) {
            unsigned char nop[4] = {0x13, 0, 0, 0};
            emit_bytes(nop, 4);
            pad -= 4;
        }
    }
    emit_fill(pad, fill);
}

static void data_items(char **a, int na, uint32_t width)
{
    int i;
    for (i = 0; i < na; i++) {
        struct value v;
        unsigned char b[8];
        uint64_t n;
        uint32_t k;
        if (!parse_whole_expr(a[i], &v))
            return;
        n = (uint64_t)v.num;
        if (!is_const(&v)) {
            n = 0;
            if (!v.add || width < 4) {
                if (final_pass)
                    error("expression cannot be relocated", a[i]);
            } else if (v.sub) {
                add_reloc(cur->size, R_RISCV_ADD32, v.add, (uint32_t)v.num);
                add_reloc(cur->size, R_RISCV_SUB32, v.sub, 0);
            } else {
                add_reloc(cur->size, R_RISCV_32, v.add, (uint32_t)v.num);
            }
        }
        for (k = 0; k < width; k++)
            b[k] = (unsigned char)(n >> (8 * k));
        emit_bytes(b, width);
    }
}

static void leb_items(char **a, int na, int is_signed)
{
    int i, total = 0;
    for (i = 0; i < na; i++) {
        struct value v;
        unsigned char b[16];
        int len = 0, more = 1, min = na == 1 ? stmt->grow : 0;
        uint64_t n;
        if (!parse_whole_expr(a[i], &v))
            return;
        if (!is_const(&v)) {
            if (final_pass)
                error("LEB128 value must be a constant", a[i]);
            v.num = 0;
        }
        n = (uint64_t)v.num;
        while (more) {
            unsigned byte = (unsigned)(n & 0x7f);
            int neg = is_signed && (int64_t)n < 0;
            n >>= 7;
            if (neg)
                n |= (uint64_t)0x7f << 57;
            if (is_signed)
                more = !((n == 0 && !(byte & 0x40)) || (n == ~(uint64_t)0 && (byte & 0x40)));
            else
                more = n != 0;
            /* Keep the length monotonic so that passes converge. */
            if (len + 1 < min)
                more = 1;
            b[len++] = (unsigned char)(byte | (more ? 0x80u : 0));
        }
        emit_bytes(b, (uint32_t)len);
        total = len;
    }
    if (na == 1 && total > stmt->grow)
        stmt->grow = total;
}

/* A redefinition is no sign of an unstable layout: run_pass() compares only the
 * last value of each pass. */
static void set_value(struct sym *s, int sec, uint32_t value, int64_t num)
{
    s->sec = sec;
    s->value = value;
    s->num = num;
    s->def_pass = pass;
}

static void set_symbol(const char *name, const char *expr)
{
    struct sym *s = sym_get(name);
    struct value v;
    if (s->def_pass == pass && !s->is_equ) {
        error("symbol is already defined", name);
        return;
    }
    if (!parse_whole_expr(expr, &v))
        return;
    s->is_equ = 1;
    if (is_const(&v)) {
        set_value(s, SEC_ABS, (uint32_t)v.num, v.num);
    } else if (v.add && !v.sub && v.add->sec >= 0) {
        set_value(s, v.add->sec, v.add->value + (uint32_t)v.num, 0);
        if (s->type == STT_NOTYPE)
            s->type = v.add->type;
        if (!s->size)
            s->size = v.add->size;
    } else if (final_pass) {
        error("unsupported symbol value", expr);
    }
}

static void section_directive(char **a, int na)
{
    char *name;
    uint32_t type, flags, entsize = 0;
    int i, attrs = 0;

    if (na < 1) {
        error("missing section name", 0);
        return;
    }
    name = a[0];
    if (name[0] == '"' && name[strlen(name) - 1] == '"') {
        name[strlen(name) - 1] = '\0';
        name++;
    }
    default_attrs(name, &type, &flags);
    if (na > 1) {
        const char *f = a[1];
        attrs = 1;
        if (*f != '"') {
            error("expected section flags", f);
            return;
        }
        flags = 0;
        for (f++; *f && *f != '"'; f++) {
            if (*f == 'a')
                flags |= SHF_ALLOC;
            else if (*f == 'w')
                flags |= SHF_WRITE;
            else if (*f == 'x')
                flags |= SHF_EXECINSTR;
            else if (*f == 'M')
                flags |= SHF_MERGE;
            else if (*f == 'S')
                flags |= SHF_STRINGS;
            else {
                error("unsupported section flag", a[1]);
                return;
            }
        }
    }
    if (na > 2) {
        const char *t = a[2][0] == '@' || a[2][0] == '%' ? a[2] + 1 : a[2];
        if (!strcmp(t, "progbits"))
            type = SHT_PROGBITS;
        else if (!strcmp(t, "nobits"))
            type = SHT_NOBITS;
        else if (!strcmp(t, "note"))
            type = SHT_NOTE;
        else if (!strcmp(t, "init_array"))
            type = SHT_INIT_ARRAY;
        else if (!strcmp(t, "fini_array"))
            type = SHT_FINI_ARRAY;
        else if (!strcmp(t, "preinit_array"))
            type = SHT_PREINIT_ARRAY;
        else {
            error("unknown section type", a[2]);
            return;
        }
    }
    if (na > 3) {
        int64_t n;
        if (const_arg(a[3], &n))
            entsize = (uint32_t)n;
    }
    i = find_section(name);
    if (i < 0)
        i = make_section(name, type, flags, entsize);
    else if (attrs && !secs[i]->size && !secs[i]->flags)
        secs[i]->flags = flags, secs[i]->type = type, secs[i]->entsize = entsize;
    switch_to(i);
}

#define MAXARGS 512

static void directive(const char *d, char *args)
{
    char *a[MAXARGS];
    int na, i;
    int64_t n, m;

    if (starts(d, ".cfi") || !strncmp(d, ".cfi_", 5) || !strcmp(d, ".ident") ||
        !strcmp(d, ".attribute") || !strcmp(d, ".loc") || !strcmp(d, ".loc_mark") ||
        !strcmp(d, ".addrsig") || !strcmp(d, ".addrsig_sym") || !strcmp(d, ".option"))
        return;
    na = split_args(args, a, MAXARGS);
    if (na > MAXARGS) {
        error("too many operands", d);
        return;
    }

    if (!strcmp(d, ".text") || !strcmp(d, ".data") || !strcmp(d, ".bss") ||
        !strcmp(d, ".rodata")) {
        named_section(d);
    } else if (!strcmp(d, ".section")) {
        section_directive(a, na);
    } else if (!strcmp(d, ".pushsection")) {
        VEC_PUSH(secstack, nstack, capstack);
        secstack[nstack++] = cur_index;
        section_directive(a, na);
    } else if (!strcmp(d, ".popsection")) {
        if (nstack)
            switch_to(secstack[--nstack]);
        else
            error(".popsection without .pushsection", 0);
    } else if (!strcmp(d, ".previous")) {
        switch_to(prev_index);
    } else if (!strcmp(d, ".globl") || !strcmp(d, ".global") || !strcmp(d, ".weak") ||
               !strcmp(d, ".local") || !strcmp(d, ".hidden") || !strcmp(d, ".internal") ||
               !strcmp(d, ".protected")) {
        for (i = 0; i < na; i++) {
            struct sym *s = sym_get(a[i]);
            if (d[1] == 'w')
                s->bind = STB_WEAK;
            else if (d[1] == 'l' && d[2] == 'o')
                s->bind = STB_LOCAL;
            else if (d[1] == 'h')
                s->other = 2;
            else if (d[1] == 'i')
                s->other = 1;
            else if (d[1] == 'p')
                s->other = 3;
            else if (s->bind != STB_WEAK)
                s->bind = STB_GLOBAL;
        }
    } else if (!strcmp(d, ".align") || !strcmp(d, ".p2align") || !strcmp(d, ".balign")) {
        uint32_t al;
        int have_fill = na > 1 && *a[1];
        m = -1;
        n = 0;
        if (na < 1 || na > 3 || !const_arg(a[0], &n)) {
            error("bad alignment", 0);
            return;
        }
        if (d[1] == 'b') {
            if (n < 0 || n > 4096 || (n & (n - 1))) {
                error("alignment must be a power of two", a[0]);
                return;
            }
            al = n ? (uint32_t)n : 1;
        } else {
            if (n < 0 || n > 12) {
                error("alignment out of range", a[0]);
                return;
            }
            al = 1u << n;
        }
        n = 0;
        if (have_fill && !const_arg(a[1], &n))
            return;
        if (na > 2 && !const_arg(a[2], &m))
            return;
        align_to(al, have_fill, (unsigned)(n & 0xff), m);
    } else if (!strcmp(d, ".byte")) {
        data_items(a, na, 1);
    } else if (!strcmp(d, ".half") || !strcmp(d, ".short") || !strcmp(d, ".2byte")) {
        data_items(a, na, 2);
    } else if (!strcmp(d, ".word") || !strcmp(d, ".long") || !strcmp(d, ".4byte") ||
               !strcmp(d, ".int")) {
        data_items(a, na, 4);
    } else if (!strcmp(d, ".quad") || !strcmp(d, ".dword") || !strcmp(d, ".8byte")) {
        data_items(a, na, 8);
    } else if (!strcmp(d, ".uleb128") || !strcmp(d, ".sleb128")) {
        leb_items(a, na, d[1] == 's');
    } else if (!strcmp(d, ".ascii") || !strcmp(d, ".asciz") || !strcmp(d, ".string")) {
        for (i = 0; i < na; i++) {
            struct buf b = {0, 0, 0};
            if (!decode_string(a[i], &b)) {
                error("bad string", a[i]);
            } else {
                if (strcmp(d, ".ascii"))
                    buf_byte(&b, 0);
                if (b.len)
                    emit_bytes(b.p, b.len);
            }
            free(b.p);
        }
    } else if (!strcmp(d, ".zero") || !strcmp(d, ".space") || !strcmp(d, ".skip")) {
        m = 0;
        if (na < 1 || na > 2 || !const_arg(a[0], &n) || (na > 1 && !const_arg(a[1], &m)))
            return;
        if (n < 0 || n > 0x4000000) {
            error("bad size", a[0]);
            return;
        }
        emit_fill((uint32_t)n, (unsigned)(m & 0xff));
    } else if (!strcmp(d, ".equ") || !strcmp(d, ".set")) {
        if (na != 2) {
            error("expected name, value", d);
            return;
        }
        set_symbol(a[0], a[1]);
    } else if (!strcmp(d, ".type")) {
        const char *t;
        if (na != 2) {
            error("expected name, type", d);
            return;
        }
        t = a[1];
        if (*t == '@' || *t == '%' || *t == '"')
            t++;
        if (!strncmp(t, "function", 8) || !strcmp(t, "STT_FUNC"))
            sym_get(a[0])->type = STT_FUNC;
        else if (!strncmp(t, "object", 6) || !strcmp(t, "STT_OBJECT"))
            sym_get(a[0])->type = STT_OBJECT;
        else if (!strncmp(t, "notype", 6))
            sym_get(a[0])->type = STT_NOTYPE;
        else
            error("unsupported symbol type", a[1]);
    } else if (!strcmp(d, ".size")) {
        struct value v;
        if (na != 2) {
            error("expected name, size", d);
            return;
        }
        if (!parse_whole_expr(a[1], &v))
            return;
        if (is_const(&v))
            sym_get(a[0])->size = (uint32_t)v.num;
        else if (final_pass)
            error(".size must be a constant", a[1]);
    } else if (!strcmp(d, ".comm") || !strcmp(d, ".lcomm")) {
        struct sym *s;
        uint32_t al = 1;
        if (na < 2 || na > 3 || !const_arg(a[1], &n))
            return;
        if (na > 2) {
            if (!const_arg(a[2], &m))
                return;
            if (m <= 0 || (m & (m - 1))) {
                error("alignment must be a power of two", a[2]);
                return;
            }
            al = (uint32_t)m;
        } else {
            while (al < 16 && (int64_t)al < n)
                al *= 2;
        }
        s = sym_get(a[0]);
        if (s->sec != SEC_UNDEF && s->def_pass == pass) {
            error("symbol is already defined", a[0]);
            return;
        }
        s->type = STT_OBJECT;
        s->size = (uint32_t)n;
        if (s->bind == STB_LOCAL || d[1] == 'l') {
            s->bind = STB_LOCAL;
            VEC_PUSH(lcomms, nlcomms, caplcomms);
            lcomms[nlcomms].s = s;
            lcomms[nlcomms].size = (uint32_t)n;
            lcomms[nlcomms].align = al;
            nlcomms++;
        } else {
            if (s->bind == BIND_UNSET)
                s->bind = STB_GLOBAL;
            sym_define(s, SEC_COMMON, al);
        }
    } else if (!strcmp(d, ".file")) {
        if (na == 1 && a[0][0] == '"') {
            struct buf b = {0, 0, 0};
            if (decode_string(a[0], &b)) {
                buf_byte(&b, 0);
                free(source_name);
                source_name = xstrdup((char *)b.p);
            }
            free(b.p);
        }
    } else {
        error("unknown directive", d);
    }
}

/* ---- source splitting ---- */

static void add_stmt(int line, char *label, char *op, char *args)
{
    VEC_PUSH(stmts, nstmts, capstmts);
    stmts[nstmts].line = line;
    stmts[nstmts].label = label;
    stmts[nstmts].op = op;
    stmts[nstmts].args = args;
    stmts[nstmts].grow = 0;
    nstmts++;
}

/* Parse one logical statement: labels followed by an optional instruction. */
static void parse_statement(int line, char *s)
{
    for (;;) {
        char *p, *q;
        while (isspace((unsigned char)*s))
            s++;
        if (!*s)
            return;
        p = s;
        while (isalnum((unsigned char)*p) || *p == '_' || *p == '.' || *p == '$')
            p++;
        q = p;
        while (*q == ' ' || *q == '\t')
            q++;
        if (p > s && *q == ':') {
            add_stmt(line, xstrndup(s, (size_t)(p - s)), 0, 0);
            s = q + 1;
            continue;
        }
        if (p > s && *q == '=' && q[1] != '=') {
            char *name = xstrndup(s, (size_t)(p - s));
            char *args = xmalloc(strlen(name) + strlen(q) + 2);
            sprintf(args, "%s,%s", name, q + 1);
            add_stmt(line, 0, xstrdup(".set"), args);
            free(name);
            return;
        }
        if (p == s || (*p && !isspace((unsigned char)*p))) {
            struct stmt tmp;
            tmp.line = line;
            stmt = &tmp;
            error("syntax error", s);
            stmt = 0;
            return;
        }
        {
            char *op = xstrndup(s, (size_t)(p - s)), *c;
            size_t n;
            for (c = op; *c; c++)
                *c = (char)tolower((unsigned char)*c);
            while (isspace((unsigned char)*p))
                p++;
            n = strlen(p);
            while (n && isspace((unsigned char)p[n - 1]))
                n--;
            add_stmt(line, 0, op, xstrndup(p, n));
        }
        return;
    }
}

/* Strip comments and split the source at newlines and ';'. */
static void split_source(char *src)
{
    struct buf b = {0, 0, 0};
    int line = 1, start_line = 1;
    char *p = src;

    for (;;) {
        char c = *p;
        if (c == '"' || c == '\'') {
            const char *e = skip_quoted(p);
            const char *nl = memchr(p, '\n', (size_t)(e - p));
            if (nl)
                e = nl;
            buf_add(&b, p, (uint32_t)(e - p));
            p += e - p;
            continue;
        }
        if (c == '#' || (c == '/' && p[1] == '/')) {
            while (*p && *p != '\n')
                p++;
            continue;
        }
        if (c == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(*p == '*' && p[1] == '/')) {
                if (*p == '\n')
                    line++;
                p++;
            }
            if (*p)
                p += 2;
            buf_byte(&b, ' ');
            continue;
        }
        if (!c || c == '\n' || c == ';') {
            buf_byte(&b, 0);
            parse_statement(start_line, (char *)b.p);
            b.len = 0;
            if (!c)
                break;
            if (c == '\n')
                line++;
            start_line = line;
            p++;
            continue;
        }
        buf_byte(&b, (unsigned char)c);
        p++;
    }
    free(b.p);
}

/* ---- passes ---- */

static void define_label(const char *name)
{
    struct sym *s;
    if (isdigit((unsigned char)name[0])) {
        struct numlabel *n;
        const char *p;
        for (p = name; *p; p++)
            if (!isdigit((unsigned char)*p)) {
                error("bad label", name);
                return;
            }
        n = numlabel(name);
        n->count++;
        s = numeric_instance(name, n->count);
    } else {
        s = sym_get(name);
        if (s->def_pass == pass) {
            error("symbol is already defined", name);
            return;
        }
    }
    sym_define(s, cur_index, cur->size);
}

static void run_pass(void)
{
    int i;
    changed = 0;
    for (i = 0; i < nsecs; i++) {
        secs[i]->size = 0;
        secs[i]->data.len = 0;
        secs[i]->nrel = 0;
    }
    for (i = 0; i < nsyms; i++)
        syms[i]->used = 0;
    for (i = 0; i < nnums; i++)
        nums[i].count = 0;
    nlcomms = nstack = ndots = nanons = 0;
    reset_hi_records();
    cur_index = prev_index = 0;
    cur = secs[0];

    for (i = 0; i < nstmts; i++) {
        stmt = &stmts[i];
        if (stmt->label) {
            define_label(stmt->label);
        } else if (stmt->op[0] == '.') {
            char *args = xstrdup(stmt->args);
            directive(stmt->op, args);
            free(args);
        } else {
            char *args = xstrdup(stmt->args), *a[8];
            int na = split_args(args, a, 8);
            if (na > 8 || !assemble_insn(stmt->op, a, na > 8 ? 8 : na))
                error("unknown instruction", stmt->op);
            free(args);
        }
    }
    stmt = 0;

    /* Like GNU as, pad code sections to their own alignment. */
    for (i = 0; i < nsecs; i++)
        if ((secs[i]->flags & SHF_EXECINSTR) && secs[i]->type != SHT_NOBITS) {
            switch_to(i);
            align_to(secs[i]->align, 0, 0, -1);
        }

    /* Local commons go at the end of .bss. */
    if (nlcomms) {
        named_section(".bss");
        for (i = 0; i < nlcomms; i++) {
            align_to(lcomms[i].align, 1, 0, -1);
            sym_define(lcomms[i].s, cur_index, cur->size);
            emit_fill(lcomms[i].size, 0);
        }
    }

    for (i = 0; i < nsyms; i++) {
        struct sym *s = syms[i];
        if (!s->is_equ)
            continue;
        if (s->sec != s->last_sec || s->value != s->last_value || s->num != s->last_num)
            changed = 1;
        s->last_sec = s->sec;
        s->last_value = s->value;
        s->last_num = s->num;
    }
}

static int assemble(void)
{
    make_section(".text", SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR, 0);
    make_section(".data", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE, 0);
    make_section(".bss", SHT_NOBITS, SHF_ALLOC | SHF_WRITE, 0);
    secs[0]->align = 4;

    for (pass = 1; pass <= 100; pass++) {
        run_pass();
        if (nerrors)
            return 0;
        if (pass > 1 && !changed)
            break;
    }
    final_pass = 1;
    pass++;
    run_pass();
    if (changed && !nerrors)
        error("layout did not converge", 0);
    return !nerrors;
}

static void usage(void)
{
    fprintf(stderr, "usage: nas [-o out.o] file.s\n");
    exit(2);
}

int main(int argc, char **argv)
{
    const char *out = "a.out";
    unsigned char *src;
    uint32_t size;
    int i;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-o")) {
            if (++i == argc)
                usage();
            out = argv[i];
        } else if (!strncmp(a, "-march=", 7) || !strncmp(a, "-mabi=", 6) ||
                   !strcmp(a, "-mno-relax") || !strcmp(a, "-mrelax") || !strcmp(a, "-g") ||
                   !strcmp(a, "-fno-pic") || !strncmp(a, "-misa-spec=", 11)) {
            continue;
        } else if (a[0] == '-' && a[1]) {
            usage();
        } else if (input_name) {
            usage();
        } else {
            input_name = a;
        }
    }
    if (!input_name)
        usage();
    src = read_file(input_name, &size);
    if (!src) {
        fprintf(stderr, "nas: cannot read %s\n", input_name);
        return 1;
    }
    if (strlen((char *)src) != size) {
        fprintf(stderr, "nas: %s: NUL byte in source\n", input_name);
        return 1;
    }
    split_source((char *)src);
    if (nerrors || !assemble()) {
        remove(out);
        return 1;
    }
    if (!write_object(out, secs, nsecs, syms, nsyms, source_name)) {
        fprintf(stderr, "nas: cannot write %s\n", out);
        remove(out);
        return 1;
    }
    return 0;
}
