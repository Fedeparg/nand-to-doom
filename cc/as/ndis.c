/* ndis: disassembler and canonical object dumper.
 *
 *   ndis file        disassembly of the executable sections
 *   ndis -r file...  the same with the relocations under their instructions
 *   ndis -s file     assembly that nas reassembles to the same words
 *   ndis -c file.o   canonical dump of a relocatable object, for comparing
 *                    the output of two assemblers */
#include "isa.h"
#include "util.h"

struct shdr {
    const char *name;
    uint32_t type, flags, addr, off, size, link, info;
};

static unsigned char *img;
static uint32_t img_size;
static struct shdr *sh;
static uint32_t nsh;

static void bad(const char *msg)
{
    fprintf(stderr, "ndis: %s\n", msg);
    exit(1);
}

static const unsigned char *at(uint32_t off, uint32_t len)
{
    if (off > img_size || len > img_size - off)
        bad("truncated file");
    return img + off;
}

static void load(const char *path)
{
    uint32_t shoff, strndx, i, stroff, strsize;
    img = read_file(path, &img_size);
    if (!img)
        bad("cannot read input");
    if (img_size < EHDR_SIZE || memcmp(img, "\177ELF\001\001", 6))
        bad("not an ELF32 little-endian file");
    shoff = get32(img + 32);
    nsh = get16(img + 48);
    strndx = get16(img + 50);
    at(shoff, nsh * SHDR_SIZE);
    if (strndx >= nsh)
        bad("bad section name table");
    stroff = get32(img + shoff + strndx * SHDR_SIZE + 16);
    strsize = get32(img + shoff + strndx * SHDR_SIZE + 20);
    at(stroff, strsize);
    sh = xmalloc(nsh * sizeof *sh);
    for (i = 0; i < nsh; i++) {
        const unsigned char *p = img + shoff + i * SHDR_SIZE;
        uint32_t n = get32(p);
        sh[i].name = n < strsize ? (const char *)img + stroff + n : "";
        sh[i].type = get32(p + 4);
        sh[i].flags = get32(p + 8);
        sh[i].addr = get32(p + 12);
        sh[i].off = get32(p + 16);
        sh[i].size = get32(p + 20);
        sh[i].link = get32(p + 24);
        sh[i].info = get32(p + 28);
        if (sh[i].type != SHT_NOBITS)
            at(sh[i].off, sh[i].size);
    }
}

/* ---- disassembly ---- */

static const char *R(uint32_t n)
{
    return reg_names[n & 31];
}

static uint32_t sext(uint32_t v, int bits)
{
    uint32_t m = 1u << (bits - 1);
    return (v ^ m) - m;
}

static void rel_target(char *out, uint32_t off, int source, uint32_t pc)
{
    int neg = (off & 0x80000000u) != 0;
    if (source)
        sprintf(out, ".%c%lu", neg ? '-' : '+', (unsigned long)(neg ? 0u - off : off));
    else
        sprintf(out, "0x%lx", (unsigned long)((pc + off) & 0xffffffffu));
}

static void fence_name(char *out, uint32_t bits)
{
    int i, n = 0;
    for (i = 0; i < 4; i++)
        if (bits & (8u >> i))
            out[n++] = "iorw"[i];
    if (!n)
        out[n++] = '0';
    out[n] = '\0';
}

static int decode(uint32_t w, uint32_t pc, int source, char *out)
{
    uint32_t rd = (w >> 7) & 31, rs1 = (w >> 15) & 31, rs2 = (w >> 20) & 31;
    long imm_i = (long)(int32_t)sext(w >> 20, 12);
    const struct insn *in;
    char t[32], a[8], b[8];
    int i;

    for (i = 0; i < ninsns; i++) {
        uint32_t mask;
        in = &insns[i];
        switch (in->fmt) {
        case F_R: mask = 0xfe00707f; break;
        case F_SHIFT: mask = 0xfe00707f; break;
        case F_U: case F_JAL: mask = 0x7f; break;
        case F_AMO: mask = 0xf800707f; break;
        case F_LR: mask = 0xf9f0707f; break;
        case F_NONE: mask = 0xffffffffu; break;
        case F_FENCE: mask = 0xf00fffff; break;
        case F_SFENCE: mask = 0xfe007fff; break;
        default: mask = 0x707f; break;
        }
        if ((w & mask) != in->match)
            continue;
        switch (in->fmt) {
        case F_R:
            sprintf(out, "%s %s, %s, %s", in->name, R(rd), R(rs1), R(rs2));
            break;
        case F_I:
            sprintf(out, "%s %s, %s, %ld", in->name, R(rd), R(rs1), imm_i);
            break;
        case F_SHIFT:
            sprintf(out, "%s %s, %s, %lu", in->name, R(rd), R(rs1), (unsigned long)rs2);
            break;
        case F_LOAD:
        case F_JALR:
            sprintf(out, "%s %s, %ld(%s)", in->name, R(rd), imm_i, R(rs1));
            break;
        case F_STORE:
            sprintf(out, "%s %s, %ld(%s)", in->name, R(rs2),
                    (long)(int32_t)sext(((w >> 25) << 5) | rd, 12), R(rs1));
            break;
        case F_BRANCH:
            rel_target(t, sext((((w >> 31) & 1) << 12) | (((w >> 7) & 1) << 11) |
                               (((w >> 25) & 63) << 5) | (((w >> 8) & 15) << 1), 13),
                       source, pc);
            sprintf(out, "%s %s, %s, %s", in->name, R(rs1), R(rs2), t);
            break;
        case F_U:
            sprintf(out, "%s %s, 0x%lx", in->name, R(rd), (unsigned long)(w >> 12));
            break;
        case F_JAL:
            rel_target(t, sext((((w >> 31) & 1) << 20) | (((w >> 12) & 255) << 12) |
                               (((w >> 20) & 1) << 11) | (((w >> 21) & 1023) << 1), 21),
                       source, pc);
            sprintf(out, "%s %s, %s", in->name, R(rd), t);
            break;
        case F_AMO:
        case F_LR: {
            static const char *const order[] = {"", ".rl", ".aq", ".aqrl"};
            if (in->fmt == F_AMO)
                sprintf(out, "%s%s %s, %s, (%s)", in->name, order[(w >> 25) & 3], R(rd),
                        R(rs2), R(rs1));
            else
                sprintf(out, "%s%s %s, (%s)", in->name, order[(w >> 25) & 3], R(rd), R(rs1));
            break;
        }
        case F_CSR:
        case F_CSRI: {
            const char *c = csr_name(w >> 20);
            char num[16];
            if (!c) {
                sprintf(num, "0x%lx", (unsigned long)(w >> 20));
                c = num;
            }
            if (in->fmt == F_CSR)
                sprintf(out, "%s %s, %s, %s", in->name, R(rd), c, R(rs1));
            else
                sprintf(out, "%s %s, %s, %lu", in->name, R(rd), c, (unsigned long)rs1);
            break;
        }
        case F_NONE:
            strcpy(out, in->name);
            break;
        case F_FENCE:
            fence_name(a, (w >> 24) & 15);
            fence_name(b, (w >> 20) & 15);
            sprintf(out, "%s %s, %s", in->name, a, b);
            break;
        default:
            sprintf(out, "%s %s, %s", in->name, R(rs1), R(rs2));
            break;
        }
        return 1;
    }
    return 0;
}

static void symbols_at(uint32_t shndx, uint32_t addr)
{
    uint32_t i, k;
    for (i = 0; i < nsh; i++) {
        if (sh[i].type != SHT_SYMTAB || sh[i].link >= nsh)
            continue;
        for (k = 1; k < sh[i].size / SYM_SIZE; k++) {
            const unsigned char *s = img + sh[i].off + k * SYM_SIZE;
            const struct shdr *str = &sh[sh[i].link];
            uint32_t n = get32(s);
            const char *name = n < str->size ? (const char *)img + str->off + n : "";
            if (get16(s + 14) == shndx && get32(s + 4) == addr && *name && *name != '$' &&
                (s[12] & 15) != STT_SECTION && strcmp(name, ".L0 "))
                printf("%08lx <%s>:\n", (unsigned long)addr, name);
        }
    }
}

static const char *const rel_names[] = {
    "NONE", "32", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    "BRANCH", "JAL", "CALL", "CALL_PLT", 0, 0, 0, "PCREL_HI20",
    "PCREL_LO12_I", "PCREL_LO12_S", "HI20", "LO12_I", "LO12_S"
};

static void relocations_at(uint32_t shndx, uint32_t off)
{
    uint32_t i, k;
    for (i = 0; i < nsh; i++) {
        if (sh[i].type != SHT_RELA || sh[i].info != shndx || sh[i].link >= nsh)
            continue;
        for (k = 0; k < sh[i].size / RELA_SIZE; k++) {
            const unsigned char *p = img + sh[i].off + k * RELA_SIZE, *s;
            const struct shdr *tab = &sh[sh[i].link], *str;
            uint32_t type = get32(p + 4) & 255, sym = get32(p + 4) >> 8, n, ndx;
            const char *name;
            long addend = (long)(int32_t)get32(p + 8);
            if (get32(p) - off >= 4)
                continue;
            if (sym >= tab->size / SYM_SIZE || tab->link >= nsh)
                bad("bad relocation symbol");
            s = img + tab->off + sym * SYM_SIZE;
            str = &sh[tab->link];
            n = get32(s);
            ndx = get16(s + 14);
            name = (s[12] & 15) == STT_SECTION && ndx < nsh ? sh[ndx].name
                   : n < str->size ? (const char *)img + str->off + n : "";
            printf("\t\t\t%lx: R_RISCV_", (unsigned long)get32(p));
            if (type < sizeof rel_names / sizeof *rel_names && rel_names[type])
                printf("%s", rel_names[type]);
            else
                printf("%lu", (unsigned long)type);
            printf("\t%s", name);
            if (addend)
                printf("%c0x%lx", addend < 0 ? '-' : '+', (unsigned long)(addend < 0 ? -addend : addend));
            putchar('\n');
        }
    }
}

static void disassemble(int source, int relocs)
{
    uint32_t i, off;
    for (i = 0; i < nsh; i++) {
        if (!(sh[i].flags & SHF_EXECINSTR) || sh[i].type == SHT_NOBITS || !sh[i].size)
            continue;
        if (source)
            printf("\t.section %s,\"ax\",@progbits\n", sh[i].name);
        else
            printf("\nDisassembly of section %s:\n", sh[i].name);
        for (off = 0; off + 4 <= sh[i].size; off += 4) {
            uint32_t w = get32(img + sh[i].off + off), pc = sh[i].addr + off;
            char text[96];
            if (!decode(w, pc, source, text))
                sprintf(text, ".word 0x%08lx", (unsigned long)w);
            if (source) {
                printf("\t%s\n", text);
            } else {
                symbols_at(i, pc);
                printf("%8lx:\t%08lx\t%s\n", (unsigned long)pc, (unsigned long)w, text);
                if (relocs)
                    relocations_at(i, off);
            }
        }
    }
}

/* ---- canonical dump ---- */

struct sym {
    const char *name;
    uint32_t value, size, shndx;
    int bind, type, other;
};

static struct sym *syms;
static uint32_t nsyms;

static void load_symbols(void)
{
    uint32_t i, k;
    for (i = 0; i < nsh; i++) {
        const struct shdr *str;
        if (sh[i].type != SHT_SYMTAB || sh[i].link >= nsh)
            continue;
        str = &sh[sh[i].link];
        nsyms = sh[i].size / SYM_SIZE;
        syms = xmalloc(nsyms * sizeof *syms);
        for (k = 0; k < nsyms; k++) {
            const unsigned char *s = img + sh[i].off + k * SYM_SIZE;
            uint32_t n = get32(s);
            syms[k].name = n < str->size ? (const char *)img + str->off + n : "";
            syms[k].value = get32(s + 4);
            syms[k].size = get32(s + 8);
            syms[k].bind = s[12] >> 4;
            syms[k].type = s[12] & 15;
            syms[k].other = s[13];
            syms[k].shndx = get16(s + 14);
        }
    }
}

static const char *secname(uint32_t n)
{
    if (n == SHN_UNDEF)
        return "UND";
    if (n == SHN_ABS)
        return "ABS";
    if (n == SHN_COMMON)
        return "COM";
    return n < nsh ? sh[n].name : "?";
}

/* Compiler-local and anonymous symbols are compared by location, not by name. */
static int anonymous(const struct sym *s)
{
    return s->bind == STB_LOCAL && s->shndx != SHN_UNDEF &&
           (s->type == STT_SECTION || !*s->name || *s->name == '$' ||
            (s->name[0] == '.' && s->name[1] == 'L'));
}

struct rel {
    uint32_t off, type, sym, addend;
};

static int rel_cmp(const void *a, const void *b)
{
    const struct rel *x = a, *y = b;
    if (x->off != y->off)
        return x->off < y->off ? -1 : 1;
    return x->type < y->type ? -1 : x->type > y->type;
}

static int line_cmp(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static void dump_section(uint32_t n)
{
    const struct shdr *s = &sh[n];
    unsigned char *d = 0;
    struct rel *rel = 0;
    uint32_t nrel = 0, i, k;

    for (i = 0; i < nsh; i++)
        if (sh[i].type == SHT_RELA && sh[i].info == n) {
            nrel = sh[i].size / RELA_SIZE;
            rel = xmalloc(nrel * sizeof *rel);
            for (k = 0; k < nrel; k++) {
                const unsigned char *p = img + sh[i].off + k * RELA_SIZE;
                rel[k].off = get32(p);
                rel[k].sym = get32(p + 4) >> 8;
                rel[k].type = get32(p + 4) & 255;
                rel[k].addend = get32(p + 8);
                if (rel[k].sym >= nsyms)
                    bad("bad relocation symbol");
            }
            if (nrel)
                qsort(rel, nrel, sizeof *rel, rel_cmp);
        }
    printf("section %s type %lu flags %lx size %lu\n", s->name, (unsigned long)s->type,
           (unsigned long)(s->flags & 7), (unsigned long)s->size);
    if (s->type != SHT_NOBITS && s->size) {
        d = xmalloc(s->size);
        memcpy(d, img + s->off, s->size);
    }
    /* Clear the fields the linker will overwrite. */
    for (k = 0; d && k < nrel; k++) {
        uint32_t off = rel[k].off, mask = 0xffffffffu;
        switch (rel[k].type) {
        case R_RISCV_BRANCH: case R_RISCV_LO12_S: case R_RISCV_PCREL_LO12_S:
            mask = 0xfe000f80u; break;
        case R_RISCV_JAL: case R_RISCV_HI20: case R_RISCV_PCREL_HI20:
        case R_RISCV_CALL: case R_RISCV_CALL_PLT:
            mask = 0xfffff000u; break;
        case R_RISCV_LO12_I: case R_RISCV_PCREL_LO12_I:
            mask = 0xfff00000u; break;
        default: break;
        }
        if (off + 4 <= s->size)
            put32(d + off, get32(d + off) & ~mask);
        if ((rel[k].type == R_RISCV_CALL || rel[k].type == R_RISCV_CALL_PLT) &&
            off + 8 <= s->size)
            put32(d + off + 4, get32(d + off + 4) & 0x000fffffu);
    }
    for (i = 0; d && i < s->size; i++)
        printf("%02x%c", d[i], i % 16 == 15 || i + 1 == s->size ? '\n' : ' ');
    for (k = 0; k < nrel; k++) {
        const struct sym *y = &syms[rel[k].sym];
        printf("rel %lx %lu ", (unsigned long)rel[k].off, (unsigned long)rel[k].type);
        if (anonymous(y))
            printf("%s+0x%lx\n", secname(y->shndx),
                   (unsigned long)((y->value + rel[k].addend) & 0xffffffffu));
        else
            printf("%s%+ld\n", y->name, (long)(int32_t)rel[k].addend);
    }
    free(d);
    free(rel);
}

static void canonical(void)
{
    char **lines;
    uint32_t i, j, n = 0, *order, norder = 0;

    load_symbols();
    /* Allocated, non-empty sections in name order. */
    order = xmalloc(nsh * sizeof *order);
    for (i = 0; i < nsh; i++)
        if ((sh[i].flags & SHF_ALLOC) && sh[i].size) {
            for (j = norder++; j && strcmp(sh[order[j - 1]].name, sh[i].name) > 0; j--)
                order[j] = order[j - 1];
            order[j] = i;
        }
    for (i = 0; i < norder; i++)
        dump_section(order[i]);

    lines = xmalloc((nsyms + 1) * sizeof *lines);
    for (i = 1; i < nsyms; i++) {
        const struct sym *s = &syms[i];
        char *l;
        if (anonymous(s) || s->type == STT_FILE || s->type == STT_SECTION || !*s->name)
            continue;
        l = xmalloc(strlen(s->name) + strlen(secname(s->shndx)) + 80);
        sprintf(l, "sym %s bind %d type %d other %d %s value %lx size %lu", s->name, s->bind,
                s->type, s->other, secname(s->shndx), (unsigned long)s->value,
                (unsigned long)s->size);
        lines[n++] = l;
    }
    if (n)
        qsort(lines, n, sizeof *lines, line_cmp);
    for (i = 0; i < n; i++)
        puts(lines[i]);
}

int main(int argc, char **argv)
{
    int mode = 0;
    const char *path;
    int i;
    if (argc >= 3 && !strcmp(argv[1], "-r")) {
        for (i = 2; i < argc; i++) {
            load(argv[i]);
            printf("\n%s:\n", argv[i]);
            disassemble(0, 1);
            free(sh);
            free(img);
        }
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "-c"))
        mode = 'c';
    else if (argc == 3 && !strcmp(argv[1], "-s"))
        mode = 's';
    else if (argc != 2) {
        fprintf(stderr, "usage: ndis [-c | -s] file\n       ndis -r file...\n");
        return 2;
    }
    path = argv[argc - 1];
    load(path);
    if (mode == 'c')
        canonical();
    else
        disassemble(mode == 's', 0);
    return 0;
}
