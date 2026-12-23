/* nnm: symbol table lister for ELF32 objects, executables and archives, with
 * the default output of the traditional nm.
 *
 *   nnm [-A] [-g] [-u] file...
 *
 *   -A  the file (and archive member) in front of every line
 *   -g  external symbols only      -u  undefined symbols only */
#include "../as/util.h"
#include "arfmt.h"

struct sym {
    const char *name;
    uint32_t value;
    char kind;
};

static int prefix, external, undefined, status;

static void complain(const char *file, const char *what)
{
    fprintf(stderr, "nnm: %s: %s\n", file, what);
    status = 1;
}

static int by_name(const void *a, const void *b)
{
    const struct sym *x = a, *y = b;
    int c = strcmp(x->name, y->name);

    if (c)
        return c;
    return x->value < y->value ? -1 : x->value > y->value;
}

static char letter(const unsigned char *p, const unsigned char *shdrs, uint32_t nsh)
{
    int bind = p[12] >> 4, type = p[12] & 15;
    uint32_t shndx = get16(p + 14), flags, stype;
    char c;

    if (bind == STB_WEAK)
        return shndx == SHN_UNDEF ? (type == STT_OBJECT ? 'v' : 'w') : type == STT_OBJECT ? 'V' : 'W';
    if (shndx == SHN_UNDEF)
        return 'U';
    if (shndx == SHN_COMMON)
        return 'C';
    if (shndx == SHN_ABS) {
        c = 'A';
    } else if (shndx < nsh) {
        stype = get32(shdrs + shndx * SHDR_SIZE + 4);
        flags = get32(shdrs + shndx * SHDR_SIZE + 8);
        c = flags & SHF_EXECINSTR ? 'T' : !(flags & SHF_ALLOC) ? 'N' : stype == SHT_NOBITS ? 'B'
          : flags & SHF_WRITE ? 'D' : 'R';
    } else {
        return '?';
    }
    return bind == STB_LOCAL ? (char)(c - 'A' + 'a') : c;
}

/* file: what to print with -A and in diagnostics */
static void list_object(const char *file, const unsigned char *img, uint32_t size)
{
    uint32_t shoff, nsh, i, k, n = 0, count;
    const unsigned char *sh, *symtab, *str;
    struct sym *v;

    if (size < EHDR_SIZE || memcmp(img, "\177ELF\001\001", 6)) {
        complain(file, "not an ELF32 little-endian file");
        return;
    }
    shoff = get32(img + 32);
    nsh = get16(img + 48);
    if (shoff > size || nsh * SHDR_SIZE > size - shoff) {
        complain(file, "truncated file");
        return;
    }
    for (i = 0; i < nsh; i++)
        if (get32(img + shoff + i * SHDR_SIZE + 4) == SHT_SYMTAB)
            break;
    if (i == nsh) {
        complain(file, "no symbols");
        return;
    }
    sh = img + shoff + i * SHDR_SIZE;
    count = get32(sh + 20) / SYM_SIZE;
    k = get32(sh + 24);
    if (k >= nsh || get32(sh + 16) > size || get32(sh + 20) > size - get32(sh + 16)) {
        complain(file, "bad symbol table");
        return;
    }
    symtab = img + get32(sh + 16);
    sh = img + shoff + k * SHDR_SIZE;
    if (get32(sh + 16) > size || get32(sh + 20) > size - get32(sh + 16) || !get32(sh + 20)
        || img[get32(sh + 16) + get32(sh + 20) - 1]) {
        complain(file, "bad string table");
        return;
    }
    str = img + get32(sh + 16);
    v = xmalloc(count * sizeof *v);
    for (k = 1; k < count; k++) {
        const unsigned char *p = symtab + k * SYM_SIZE;
        int type = p[12] & 15;

        if (type == STT_SECTION || type == STT_FILE || get32(p) >= get32(sh + 20))
            continue;
        if (external && p[12] >> 4 == STB_LOCAL)
            continue;
        if (undefined && get16(p + 14) != SHN_UNDEF)
            continue;
        v[n].name = (const char *)str + get32(p);
        v[n].value = get32(p + 4);
        v[n].kind = letter(p, img + shoff, nsh);
        n += *v[n].name != 0;
    }
    if (n)
        qsort(v, n, sizeof *v, by_name);
    for (k = 0; k < n; k++) {
        if (prefix)
            printf("%s:", file);
        if (v[k].kind == 'U' || v[k].kind == 'w' || v[k].kind == 'v')
            printf("%8s %c %s\n", "", v[k].kind, v[k].name);
        else
            printf("%08lx %c %s\n", (unsigned long)v[k].value, v[k].kind, v[k].name);
    }
    free(v);
}

/* The name of a member: "name/" or "/offset" into the long name table. */
static char *member_name(const unsigned char *hdr, const unsigned char *names, uint32_t len)
{
    const char *p = (const char *)hdr;
    uint32_t n = 0, off = 0;

    if (p[0] == '/' && p[1] >= '0' && p[1] <= '9') {
        for (n = 1; n < 16 && p[n] >= '0' && p[n] <= '9'; n++)
            off = off * 10 + (uint32_t)(p[n] - '0');
        for (n = off; n < len && names[n] != '/' && names[n] != '\n'; n++)
            ;
        return off < len ? xstrndup((const char *)names + off, n - off) : xstrdup("?");
    }
    while (n < 16 && p[n] != '/' && p[n] != ' ')
        n++;
    return xstrndup(p, n);
}

static void list_archive(const char *file, const unsigned char *img, uint32_t size)
{
    const unsigned char *names = NULL;
    uint32_t off = AR_MAGIC_LEN, len, nlen = 0;

    while (off + AR_HDR_SIZE <= size) {
        const unsigned char *hdr = img + off, *data = hdr + AR_HDR_SIZE;

        if (!ar_member_size(hdr, &len) || len > size - off - AR_HDR_SIZE) {
            complain(file, "malformed archive");
            return;
        }
        if (hdr[0] == '/' && hdr[1] == '/') {
            names = data;
            nlen = len;
        } else if (!(hdr[0] == '/' && hdr[1] == ' ')) {
            char *name = member_name(hdr, names, nlen), *full;

            full = xmalloc(strlen(file) + strlen(name) + 2);
            sprintf(full, "%s:%s", file, name);
            if (!prefix)
                printf("\n%s:\n", name);
            list_object(full, data, len);
            free(full);
            free(name);
        }
        off += AR_HDR_SIZE + len + (len & 1);
    }
}

int main(int argc, char **argv)
{
    int i, k, files = 0;

    for (i = 1; i < argc && argv[i][0] == '-'; i++)
        for (k = 1; argv[i][k]; k++) {
            if (argv[i][k] == 'A') {
                prefix = 1;
            } else if (argv[i][k] == 'g') {
                external = 1;
            } else if (argv[i][k] == 'u') {
                undefined = 1;
            } else {
                i = argc;
                break;
            }
        }
    if (i >= argc) {
        fprintf(stderr, "usage: nnm [-A] [-g] [-u] file...\n");
        return 2;
    }
    files = argc - i;
    for (; i < argc; i++) {
        uint32_t size;
        unsigned char *img = read_file(argv[i], &size);

        if (!img) {
            complain(argv[i], "cannot read");
            continue;
        }
        if (size >= AR_MAGIC_LEN && !memcmp(img, AR_MAGIC, AR_MAGIC_LEN)) {
            list_archive(argv[i], img, size);
        } else {
            if (files > 1 && !prefix)
                printf("\n%s:\n", argv[i]);
            list_object(argv[i], img, size);
        }
        free(img);
    }
    return status;
}
