/* nar: ar archives in System V / GNU format with a symbol index.
 *
 *   nar rcs lib.a file.o...   insert or replace members and rebuild the index
 *   nar t lib.a               list members
 *   nar x lib.a [name...]     extract members
 *
 * Output is deterministic: zero times and owners, mode 644. */
#include "../as/util.h"
#include "arfmt.h"

struct member {
    char *name;
    const unsigned char *data;
    uint32_t size;
};

static struct member *members;
static int nmembers, capmembers;

static void fatal(const char *msg, const char *arg)
{
    fprintf(stderr, "nar: %s: %s\n", arg, msg);
    exit(1);
}

static const char *base_name(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static void add_member(char *name, const unsigned char *data, uint32_t size)
{
    VEC_PUSH(members, nmembers, capmembers);
    members[nmembers].name = name;
    members[nmembers].data = data;
    members[nmembers].size = size;
    nmembers++;
}

static int load_archive(const char *path)
{
    uint32_t size, off = AR_MAGIC_LEN, msize = 0, names_size = 0;
    unsigned char *data = read_file(path, &size);
    const unsigned char *names = NULL;

    if (!data)
        return 0;
    if (size < AR_MAGIC_LEN || memcmp(data, AR_MAGIC, AR_MAGIC_LEN))
        fatal("not an archive", path);
    while (off < size) {
        const unsigned char *h = data + off;
        char hname[17];
        const char *s;
        int len = 0;
        if (size - off < AR_HDR_SIZE || !ar_member_size(h, &msize) ||
            msize > size - off - AR_HDR_SIZE)
            fatal("malformed archive", path);
        memcpy(hname, h, 16);
        hname[16] = '\0';
        off += AR_HDR_SIZE;
        if (!strncmp(hname, "// ", 3)) {
            names = data + off;
            names_size = msize;
        } else if (strncmp(hname, "/ ", 2)) {
            s = hname;
            if (hname[0] == '/') {
                uint32_t n = (uint32_t)strtoul(hname + 1, NULL, 10);
                if (!names || n >= names_size)
                    fatal("malformed archive name", path);
                s = (const char *)names + n;
                while (n + (uint32_t)len < names_size && s[len] != '/' && s[len] != '\n')
                    len++;
            } else {
                while (len < 16 && s[len] != '/')
                    len++;
                while (len && s[len - 1] == ' ')
                    len--;
            }
            add_member(xstrndup(s, (size_t)len), data + off, msize);
        }
        off += msize + (msize & 1);
    }
    return 1;
}

/* Collect the global definitions of an ELF32 object into the index strings. */
static uint32_t object_symbols(const struct member *m, struct buf *names, uint32_t offset,
                               struct buf *offsets)
{
    const unsigned char *d = m->data, *sh;
    uint32_t shoff, nsh, i, k, count = 0;

    if (m->size < EHDR_SIZE || memcmp(d, "\177ELF\001\001", 6))
        return 0;
    shoff = get32(d + 32);
    nsh = get16(d + 48);
    if (shoff > m->size || nsh * SHDR_SIZE > m->size - shoff)
        fatal("malformed object", m->name);
    sh = d + shoff;
    for (i = 0; i < nsh; i++) {
        const unsigned char *h = sh + i * SHDR_SIZE, *str;
        uint32_t off, size, link, first, stroff, strsize;
        if (get32(h + 4) != SHT_SYMTAB)
            continue;
        off = get32(h + 16);
        size = get32(h + 20);
        link = get32(h + 24);
        first = get32(h + 28);
        if (link >= nsh || off > m->size || size > m->size - off)
            fatal("malformed object", m->name);
        str = sh + link * SHDR_SIZE;
        stroff = get32(str + 16);
        strsize = get32(str + 20);
        if (stroff > m->size || strsize > m->size - stroff)
            fatal("malformed object", m->name);
        for (k = first; k < size / SYM_SIZE; k++) {
            const unsigned char *s = d + off + k * SYM_SIZE;
            uint32_t n = get32(s);
            int bind = s[12] >> 4;
            unsigned char be[4];
            if ((bind != STB_GLOBAL && bind != STB_WEAK) || get16(s + 14) == SHN_UNDEF)
                continue;
            if (n >= strsize || !memchr(d + stroff + n, 0, strsize - n))
                fatal("malformed object", m->name);
            buf_add(names, d + stroff + n, (uint32_t)strlen((const char *)d + stroff + n) + 1);
            be[0] = (unsigned char)(offset >> 24);
            be[1] = (unsigned char)(offset >> 16);
            be[2] = (unsigned char)(offset >> 8);
            be[3] = (unsigned char)offset;
            buf_add(offsets, be, 4);
            count++;
        }
    }
    return count;
}

static void header(struct buf *out, const char *name, uint32_t size, int special)
{
    char h[128];
    /* The long-name table has blank metadata; everything else is zeroed. */
    if (special)
        sprintf(h, "%-48s%-10lu`\n", name, (unsigned long)size);
    else
        sprintf(h, "%-16s%-12s%-6s%-6s%-8s%-10lu`\n", name, "0", "0", "0", "644",
                (unsigned long)size);
    buf_add(out, h, AR_HDR_SIZE);
}

static void pad(struct buf *out)
{
    if (out->len & 1)
        buf_byte(out, '\n');
}

static void write_archive(const char *path)
{
    struct buf out = {0, 0, 0}, names = {0, 0, 0}, offsets = {0, 0, 0}, longnames = {0, 0, 0};
    uint32_t *nameoff = xmalloc((size_t)nmembers * sizeof *nameoff);
    uint32_t count = 0, index_size, off, pass;
    unsigned char be[4];
    int i;

    for (i = 0; i < nmembers; i++) {
        nameoff[i] = 0;
        if (strlen(members[i].name) > 15) {
            nameoff[i] = longnames.len;
            buf_add(&longnames, members[i].name, (uint32_t)strlen(members[i].name));
            buf_add(&longnames, "/\n", 2);
        }
    }
    if (longnames.len & 1)
        buf_byte(&longnames, '\n');

    /* The index size depends only on the symbols, so a first pass measures it
     * and a second one records the real member offsets. */
    index_size = 0;
    for (pass = 0; pass < 2; pass++) {
        off = AR_MAGIC_LEN + AR_HDR_SIZE + index_size + (index_size & 1);
        if (longnames.len)
            off += AR_HDR_SIZE + longnames.len;
        names.len = offsets.len = 0;
        count = 0;
        for (i = 0; i < nmembers; i++) {
            count += object_symbols(&members[i], &names, off, &offsets);
            off += AR_HDR_SIZE + members[i].size + (members[i].size & 1);
        }
        index_size = 4 + offsets.len + names.len;
        index_size += index_size & 1;
    }

    buf_add(&out, AR_MAGIC, AR_MAGIC_LEN);
    header(&out, "/", index_size, 0);
    be[0] = (unsigned char)(count >> 24);
    be[1] = (unsigned char)(count >> 16);
    be[2] = (unsigned char)(count >> 8);
    be[3] = (unsigned char)count;
    buf_add(&out, be, 4);
    buf_add(&out, offsets.p, offsets.len);
    buf_add(&out, names.p, names.len);
    buf_align(&out, 2);
    if (longnames.len) {
        header(&out, "//", longnames.len, 1);
        buf_add(&out, longnames.p, longnames.len);
    }
    for (i = 0; i < nmembers; i++) {
        char name[32];
        if (strlen(members[i].name) > 15)
            sprintf(name, "/%lu", (unsigned long)nameoff[i]);
        else
            sprintf(name, "%s/", members[i].name);
        header(&out, name, members[i].size, 0);
        buf_add(&out, members[i].data, members[i].size);
        pad(&out);
    }
    if (!write_file(path, out.p, out.len))
        fatal("cannot write", path);
    free(nameoff);
    free(out.p);
    free(names.p);
    free(offsets.p);
    free(longnames.p);
}

static void usage(void)
{
    fputs("usage: nar {rcs|t|x} archive [file...]\n", stderr);
    exit(2);
}

int main(int argc, char **argv)
{
    const char *flags, *path;
    int op = 0, create = 0, verbose = 0, i, k, status = 0;

    if (argc < 3)
        usage();
    flags = argv[1];
    if (*flags == '-')
        flags++;
    for (; *flags; flags++) {
        if (*flags == 'r' || *flags == 't' || *flags == 'x' || *flags == 's') {
            if (*flags != 's' || !op)
                op = *flags;
        } else if (*flags == 'c') {
            create = 1;
        } else if (*flags == 'v') {
            verbose = 1;
        } else if (*flags != 'D') {
            usage();
        }
    }
    if (!op)
        usage();
    path = argv[2];
    if (!load_archive(path)) {
        if (op != 'r')
            fatal("cannot read", path);
        if (!create)
            fprintf(stderr, "nar: creating %s\n", path);
    }

    if (op == 'r') {
        for (i = 3; i < argc; i++) {
            uint32_t size;
            unsigned char *data = read_file(argv[i], &size);
            const char *name = base_name(argv[i]);
            if (!data)
                fatal("cannot read", argv[i]);
            for (k = 0; k < nmembers; k++)
                if (!strcmp(members[k].name, name))
                    break;
            if (k < nmembers) {
                members[k].data = data;
                members[k].size = size;
            } else {
                add_member(xstrdup(name), data, size);
            }
            if (verbose)
                printf("r - %s\n", argv[i]);
        }
        write_archive(path);
    } else if (op == 's') {
        write_archive(path);
    } else if (op == 't') {
        for (k = 0; k < nmembers; k++)
            puts(members[k].name);
    } else {
        for (i = 3; i < argc; i++) {
            for (k = 0; k < nmembers && strcmp(members[k].name, argv[i]); k++)
                ;
            if (k == nmembers) {
                fprintf(stderr, "nar: no member %s\n", argv[i]);
                status = 1;
            }
        }
        for (k = 0; k < nmembers; k++) {
            int want = argc == 3;
            for (i = 3; i < argc; i++)
                want |= !strcmp(members[k].name, argv[i]);
            if (!want)
                continue;
            /* Member names never contain '/', but refuse the directory entries. */
            if (!*members[k].name || !strcmp(members[k].name, ".") ||
                !strcmp(members[k].name, ".."))
                fatal("unsafe member name", path);
            if (!write_file(members[k].name, members[k].data, members[k].size))
                fatal("cannot write", members[k].name);
            if (verbose)
                printf("x - %s\n", members[k].name);
        }
    }
    return status;
}
