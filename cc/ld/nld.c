/* nld: static linker for ELF32 RISC-V objects and ar archives. */
#define _POSIX_C_SOURCE 200809L /* chmod under a strict host compiler */
#include "nld.h"

#include <sys/stat.h>

#include "../ar/arfmt.h"

int nerrors;

static const char *const out_names[OUT_COUNT] = {".text", ".rodata", ".data", ".bss"};

void err(const char *fmt, const char *a, const char *b)
{
    fputs("nld: error: ", stderr);
    fprintf(stderr, fmt, a, b);
    fputc('\n', stderr);
    nerrors++;
}

void fatal(const char *fmt, const char *a)
{
    err(fmt, a, "");
    exit(1);
}

struct input {
    const char *path;       /* file, or library name after -l */
    int lib;
    int group;              /* 0: none, else --start-group number */
    const unsigned char *data;
    uint32_t size;
};

static const char **libdirs;
static int nlibdirs, caplibdirs;

static void load_input(struct input *in)
{
    if (in->lib) {
        int i;
        for (i = 0; i < nlibdirs && !in->data; i++) {
            char *p = xmalloc(strlen(libdirs[i]) + strlen(in->path) + 8);
            sprintf(p, "%s/lib%s.a", libdirs[i], in->path);
            in->data = read_file(p, &in->size);
            if (in->data)
                in->path = p;
            else
                free(p);
        }
        if (!in->data)
            fatal("cannot find -l%s", in->path);
    } else {
        in->data = read_file(in->path, &in->size);
        if (!in->data)
            fatal("cannot read %s", in->path);
    }
}

static int is_archive(const struct input *in)
{
    return in->size >= AR_MAGIC_LEN && !memcmp(in->data, AR_MAGIC, AR_MAGIC_LEN);
}

static void load_all(struct input *in, int n)
{
    int i = 0;
    while (i < n) {
        int end = i + 1, k, added, first = 1;
        while (in[i].group && end < n && in[end].group == in[i].group)
            end++;
        /* A group is rescanned until it contributes nothing more. */
        do {
            added = 0;
            for (k = i; k < end; k++) {
                if (first)
                    load_input(&in[k]);
                if (is_archive(&in[k]))
                    added += add_archive(in[k].path, in[k].data, in[k].size);
                else if (first)
                    add_object(in[k].path, in[k].data, in[k].size);
            }
            first = 0;
        } while (in[i].group && added);
        i = end;
    }
}

/* ---- output ---- */

struct symout {
    struct buf symtab, strtab;
    uint32_t count, nlocal;
};

static void put_symbol(struct symout *s, const char *name, uint32_t value, uint32_t size,
                       int bind, int type, uint32_t shndx)
{
    buf_sym(&s->symtab, buf_str(&s->strtab, name), value, size, bind, type, 0, shndx);
    s->count++;
}

static void build_symbols(struct symout *s, const uint32_t *shndx)
{
    int i;
    uint32_t k;

    buf_str(&s->strtab, "");
    buf_sym(&s->symtab, 0, 0, 0, 0, 0, 0, 0);
    s->count = 1;
    for (i = 0; i < nobjects; i++)
        for (k = 1; k < objects[i]->nsym; k++) {
            const struct esym *y = &objects[i]->sym[k];
            const struct insec *sec;
            if (y->g || !*y->name || *y->name == '$' || y->type == STT_SECTION ||
                y->type == STT_FILE || y->shndx >= objects[i]->nsec ||
                !strncmp(y->name, ".L", 2))
                continue;
            sec = &objects[i]->sec[y->shndx];
            if (y->shndx == SHN_UNDEF || sec->out == OUT_NONE)
                continue;
            put_symbol(s, y->name, sec->addr + y->value, y->size, STB_LOCAL, y->type,
                       shndx[sec->out]);
        }
    s->nlocal = s->count;
    for (i = 0; i < nglobals; i++) {
        const struct global *g = globals[i];
        uint32_t ndx = SHN_ABS;
        int out = g->section;
        if (g->state == G_UNDEF || g->state == G_NEW)
            continue;
        if (g->state == G_UNDEF_WEAK) {
            put_symbol(s, g->name, 0, 0, STB_WEAK, STT_NOTYPE, SHN_UNDEF);
            continue;
        }
        if (!g->linker && g->state != G_COMMON && g->shndx != SHN_ABS)
            out = g->obj->sec[g->shndx].out;
        if (out != OUT_NONE && shndx[out])
            ndx = shndx[out];
        put_symbol(s, g->name, symbol_address(g), g->size,
                   g->state == G_DEF_WEAK ? STB_WEAK : STB_GLOBAL,
                   g->state == G_COMMON ? STT_OBJECT : g->type, ndx);
    }
}

static int write_output(const char *path, const struct layout *l, unsigned char **images,
                        uint32_t entry)
{
    static const uint32_t shflags[OUT_COUNT] = {
        SHF_ALLOC | SHF_EXECINSTR, SHF_ALLOC, SHF_ALLOC | SHF_WRITE, SHF_ALLOC | SHF_WRITE};
    struct buf out = {0, 0, 0}, shdrs = {0, 0, 0}, shstr = {0, 0, 0};
    struct symout sym = {{0, 0, 0}, {0, 0, 0}, 0, 0};
    uint32_t off[OUT_COUNT], shndx[OUT_COUNT], nph = 0, shnum = 1, i, name;
    uint32_t rw_memsz, symoff;
    int k, ok;

    rw_memsz = l->size[OUT_BSS] ?
        l->addr[OUT_BSS] + l->size[OUT_BSS] - l->addr[OUT_DATA] : l->size[OUT_DATA];
    nph = (l->size[OUT_TEXT] != 0) + (l->size[OUT_RODATA] != 0) + (rw_memsz != 0);

    buf_add(&out, 0, EHDR_SIZE + nph * PHDR_SIZE);
    for (k = 0; k < OUT_BSS; k++) {
        /* File offset and address agree modulo the page size. */
        if (l->size[k] || k == OUT_DATA) {
            buf_align(&out, PAGE);
            buf_add(&out, 0, l->addr[k] & (PAGE - 1));
        }
        off[k] = out.len;
        if (l->size[k])
            buf_add(&out, images[k], l->size[k]);
    }
    off[OUT_BSS] = out.len;

    buf_shdr(&shdrs, 0, SHT_NULL, 0, 0, 0, 0, 0, 0, 0, 0);
    buf_str(&shstr, "");
    for (k = 0; k < OUT_COUNT; k++) {
        shndx[k] = 0;
        if (!l->size[k])
            continue;
        shndx[k] = shnum++;
        buf_shdr(&shdrs, buf_str(&shstr, out_names[k]), k == OUT_BSS ? SHT_NOBITS : SHT_PROGBITS,
                 shflags[k], l->addr[k], off[k], l->size[k], 0, 0, l->align[k], 0);
    }

    build_symbols(&sym, shndx);
    buf_align(&out, 4);
    symoff = out.len;
    buf_add(&out, sym.symtab.p, sym.symtab.len);
    buf_shdr(&shdrs, buf_str(&shstr, ".symtab"), SHT_SYMTAB, 0, 0, symoff, sym.symtab.len,
             shnum + 1, sym.nlocal, 4, SYM_SIZE);
    shnum++;
    buf_shdr(&shdrs, buf_str(&shstr, ".strtab"), SHT_STRTAB, 0, 0, out.len, sym.strtab.len, 0, 0,
             1, 0);
    buf_add(&out, sym.strtab.p, sym.strtab.len);
    shnum++;
    name = buf_str(&shstr, ".shstrtab");
    buf_shdr(&shdrs, name, SHT_STRTAB, 0, 0, out.len, shstr.len, 0, 0, 1, 0);
    buf_add(&out, shstr.p, shstr.len);
    shnum++;
    buf_align(&out, 4);

    memcpy(out.p, "\177ELF\001\001\001", 7);
    put16(out.p + 16, ET_EXEC);
    put16(out.p + 18, EM_RISCV);
    put32(out.p + 20, 1);
    put32(out.p + 24, entry);
    put32(out.p + 28, nph ? EHDR_SIZE : 0);
    put32(out.p + 32, out.len);
    put16(out.p + 40, EHDR_SIZE);
    put16(out.p + 42, PHDR_SIZE);
    put16(out.p + 44, nph);
    put16(out.p + 46, SHDR_SIZE);
    put16(out.p + 48, shnum);
    put16(out.p + 50, shnum - 1);

    i = EHDR_SIZE;
    for (k = 0; k < OUT_BSS; k++) {
        uint32_t filesz = l->size[k], memsz = k == OUT_DATA ? rw_memsz : filesz;
        unsigned char *p;
        if (!memsz)
            continue;
        p = out.p + i;
        put32(p, PT_LOAD);
        put32(p + 4, off[k]);
        put32(p + 8, l->addr[k]);
        put32(p + 12, l->addr[k]);
        put32(p + 16, filesz);
        put32(p + 20, memsz);
        put32(p + 24, k == OUT_TEXT ? 5u : k == OUT_RODATA ? 4u : 6u);
        put32(p + 28, PAGE);
        i += PHDR_SIZE;
    }
    buf_add(&out, shdrs.p, shdrs.len);

    ok = write_file(path, out.p, out.len);
    if (ok) {
        /* a program: executable, also when an older file of that name was not */
        struct stat st;
        if (!stat(path, &st) && S_ISREG(st.st_mode) && chmod(path, 0755)) {
            err("cannot make %s executable%s", path, "");
            ok = 0;
        }
    }
    free(out.p);
    free(shdrs.p);
    free(shstr.p);
    free(sym.symtab.p);
    free(sym.strtab.p);
    return ok;
}

static void write_map(const char *path, const struct layout *l, uint32_t entry)
{
    FILE *f = fopen(path, "w");
    uint32_t i;
    int k, g;
    if (!f) {
        err("cannot write %s%s", path, "");
        return;
    }
    fprintf(f, "entry 0x%08lx\n", (unsigned long)entry);
    for (k = 0; k < OUT_COUNT; k++) {
        fprintf(f, "\n%-8s 0x%08lx 0x%lx\n", out_names[k], (unsigned long)l->addr[k],
                (unsigned long)l->size[k]);
        for (i = 0; i < l->norder; i++) {
            const struct insec *s = l->order[i];
            if (s->out == k && s->size)
                fprintf(f, "  0x%08lx 0x%-6lx %s %s\n", (unsigned long)s->addr,
                        (unsigned long)s->size, s->name, s->obj->name);
        }
    }
    fputs("\nsymbols\n", f);
    for (g = 0; g < nglobals; g++)
        if (globals[g]->state >= G_COMMON)
            fprintf(f, "  0x%08lx %s\n", (unsigned long)symbol_address(globals[g]),
                    globals[g]->name);
    fclose(f);
}

static void usage(void)
{
    fputs("usage: nld [-o out] [-e sym] [-Ttext=addr] [-L dir] [-l name] [-static] "
          "[-Map=file] file.o|lib.a...\n", stderr);
    exit(2);
}

static uint32_t parse_address(const char *s)
{
    char *end;
    unsigned long v = strtoul(s, &end, 0);
    if (!*s || *end || v > 0xffffffffu)
        fatal("bad address `%s'", s);
    return (uint32_t)v;
}

int main(int argc, char **argv)
{
    const char *output = "a.out", *entry = "_start", *map = NULL, *v;
    struct input *inputs = NULL;
    int ninputs = 0, capinputs = 0, group = 0, ngroups = 0, i;
    uint32_t text = DEFAULT_TEXT, entry_addr = 0;
    struct layout l;
    struct global *e;
    unsigned char *images[OUT_COUNT];

/* Option argument, attached or in the next word. */
#define OPTARG(n) (a[n] ? a + (n) : (++i < argc ? argv[i] : (usage(), (char *)0)))

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strncmp(a, "-Ttext=", 7)) {
            text = parse_address(a + 7);
        } else if (!strcmp(a, "-Ttext")) {
            if (++i == argc)
                usage();
            text = parse_address(argv[i]);
        } else if (!strncmp(a, "-Map=", 5)) {
            map = a + 5;
        } else if (!strcmp(a, "-static") || !strcmp(a, "-nostdlib") || !strcmp(a, "-n") ||
                   !strcmp(a, "--no-relax") || !strcmp(a, "--gc-sections") ||
                   !strcmp(a, "-melf32lriscv")) {
            continue;
        } else if (!strcmp(a, "-m")) {
            i++;
        } else if (!strcmp(a, "--start-group") || !strcmp(a, "-(")) {
            group = ++ngroups;
        } else if (!strcmp(a, "--end-group") || !strcmp(a, "-)")) {
            group = 0;
        } else if (!strncmp(a, "-o", 2)) {
            output = OPTARG(2);
        } else if (!strncmp(a, "-e", 2)) {
            entry = OPTARG(2);
        } else if (!strncmp(a, "-L", 2)) {
            v = OPTARG(2);
            VEC_PUSH(libdirs, nlibdirs, caplibdirs);
            libdirs[nlibdirs++] = v;
        } else if (!strncmp(a, "-l", 2) || a[0] != '-') {
            int lib = a[0] == '-';
            v = lib ? OPTARG(2) : a;
            VEC_PUSH(inputs, ninputs, capinputs);
            inputs[ninputs].path = v;
            inputs[ninputs].lib = lib;
            inputs[ninputs].group = group;
            inputs[ninputs].data = NULL;
            ninputs++;
        } else {
            fprintf(stderr, "nld: unsupported option %s\n", a);
            usage();
        }
    }
    if (!ninputs)
        usage();

    /* The entry symbol counts as referenced, so an archive can supply it. */
    e = global_get(entry);
    e->state = G_UNDEF;
    load_all(inputs, ninputs);

    memset(&l, 0, sizeof l);
    if (!nerrors)
        do_layout(&l, text);
    if (!nerrors) {
        for (i = 0; i < OUT_COUNT; i++)
            images[i] = i == OUT_BSS ? NULL : xmalloc(l.size[i]);
        relocate(&l, images);
        if (e->state == G_DEF || e->state == G_DEF_WEAK || e->state == G_COMMON)
            entry_addr = symbol_address(e);
        else
            err("entry symbol `%s' is not defined%s", entry, "");
    }
    if (!nerrors && map)
        write_map(map, &l, entry_addr);
    if (!nerrors && !write_output(output, &l, images, entry_addr))
        err("cannot write %s%s", output, "");
    if (nerrors) {
        remove(output);
        return 1;
    }
    return 0;
}
