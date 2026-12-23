/* Reading objects and archives, and resolving global symbols. */
#include "nld.h"

#include "../ar/arfmt.h"

struct object **objects;
int nobjects;
static int capobjects;
struct global **globals;
int nglobals;
static int capglobals;

#define HASH 4096
static struct global *hashtab[HASH];

struct global *global_get(const char *name)
{
    unsigned h = 5381;
    const char *p;
    struct global *g;
    for (p = name; *p; p++)
        h = h * 33 + (unsigned char)*p;
    h %= HASH;
    for (g = hashtab[h]; g; g = g->next)
        if (!strcmp(g->name, name))
            return g;
    g = xmalloc(sizeof *g);
    g->name = xstrdup(name);
    g->section = OUT_NONE;
    g->next = hashtab[h];
    hashtab[h] = g;
    VEC_PUSH(globals, nglobals, capglobals);
    globals[nglobals++] = g;
    return g;
}

static void resolve(struct object *o, struct esym *s)
{
    struct global *g = global_get(s->name);
    int weak = s->bind == STB_WEAK;

    s->g = g;
    if (!g->ref)
        g->ref = o;
    if (s->shndx == SHN_UNDEF) {
        if (g->state == G_NEW || (g->state == G_UNDEF_WEAK && !weak))
            g->state = weak ? G_UNDEF_WEAK : G_UNDEF;
        return;
    }
    if (s->shndx == SHN_COMMON) {
        if (g->state == G_COMMON) {
            if (s->size > g->size)
                g->size = s->size;
            if (s->value > g->align)
                g->align = s->value;
        } else if (g->state != G_DEF) {
            g->state = G_COMMON;
            g->obj = o;
            g->size = s->size;
            g->align = s->value;
            g->type = s->type;
        }
        return;
    }
    if (weak) {
        if (g->state >= G_COMMON)
            return;
        g->state = G_DEF_WEAK;
    } else {
        if (g->state == G_DEF) {
            fprintf(stderr, "nld: error: duplicate symbol `%s': defined in %s and in %s\n",
                    g->name, g->obj->name, o->name);
            nerrors++;
            return;
        }
        g->state = G_DEF;
    }
    g->obj = o;
    g->shndx = s->shndx;
    g->value = s->value;
    g->size = s->size;
    g->type = s->type;
}

static void corrupt(const struct object *o)
{
    fatal("%s: malformed object file", o->name);
}

static const unsigned char *at(const struct object *o, uint32_t off, uint32_t len)
{
    if (off > o->size || len > o->size - off)
        corrupt(o);
    return o->data + off;
}

static const char *string_at(const struct object *o, uint32_t tab, uint32_t tabsize, uint32_t n)
{
    if (n >= tabsize || !memchr(o->data + tab + n, 0, tabsize - n))
        corrupt(o);
    return (const char *)o->data + tab + n;
}

static int prefixed(const char *name, const char *prefix)
{
    size_t n = strlen(prefix);
    return !strncmp(name, prefix, n) && (!name[n] || name[n] == '.');
}

/* Decide where an allocated input section goes. */
static void classify(struct insec *s)
{
    const char *dot;

    s->out = OUT_NONE;
    if (!(s->flags & SHF_ALLOC))
        return;
    if (s->flags & SHF_TLS)
        fatal("%s: thread-local storage is not supported", s->obj->name);
    s->group = 10;
    if (s->type == SHT_NOBITS) {
        s->out = OUT_BSS;
    } else if (s->type == SHT_PREINIT_ARRAY || s->type == SHT_INIT_ARRAY ||
               s->type == SHT_FINI_ARRAY) {
        s->out = OUT_DATA;
        s->group = s->type == SHT_PREINIT_ARRAY ? 1 : s->type == SHT_INIT_ARRAY ? 2 : 3;
        dot = strrchr(s->name, '.');
        s->priority = dot && dot[1] >= '0' && dot[1] <= '9' ?
            (uint32_t)strtoul(dot + 1, NULL, 10) : 0xffffffffu;
    } else if (s->flags & SHF_EXECINSTR) {
        s->out = OUT_TEXT;
        /* Entry code first. */
        if (prefixed(s->name, ".text.init") || prefixed(s->name, ".text.entry"))
            s->group = 0;
    } else if (s->flags & SHF_WRITE) {
        s->out = OUT_DATA;
    } else {
        s->out = OUT_RODATA;
    }
}

static int rela_cmp(const void *a, const void *b)
{
    const struct rela *x = a, *y = b;
    if (x->off != y->off)
        return x->off < y->off ? -1 : 1;
    /* The order at one place matters: SET8 then SUB8, for instance. */
    return x->order < y->order ? -1 : x->order > y->order;
}

void add_object(const char *name, const unsigned char *data, uint32_t size)
{
    static uint32_t order;
    struct object *o = xmalloc(sizeof *o);
    const unsigned char *shdrs;
    uint32_t shoff, strndx, stroff, strsize, i, k, symtab = 0, first_global;

    o->name = name;
    o->data = data;
    o->size = size;
    if (size < EHDR_SIZE || memcmp(data, "\177ELF\001\001", 6))
        fatal("%s: not an ELF32 little-endian object", name);
    if (get16(data + 16) != ET_REL || get16(data + 18) != EM_RISCV)
        fatal("%s: not a RISC-V relocatable object", name);
    if (get32(data + 36) & 0xfu)
        fatal("%s: incompatible ABI (only rv32 ilp32 without compressed code)", name);
    shoff = get32(data + 32);
    o->nsec = get16(data + 48);
    strndx = get16(data + 50);
    if (get16(data + 46) != SHDR_SIZE || strndx >= o->nsec)
        corrupt(o);
    shdrs = at(o, shoff, o->nsec * SHDR_SIZE);
    stroff = get32(shdrs + strndx * SHDR_SIZE + 16);
    strsize = get32(shdrs + strndx * SHDR_SIZE + 20);
    at(o, stroff, strsize);
    o->sec = xmalloc(o->nsec * sizeof *o->sec);
    for (i = 0; i < o->nsec; i++) {
        const unsigned char *h = shdrs + i * SHDR_SIZE;
        struct insec *s = &o->sec[i];
        s->obj = o;
        s->name = string_at(o, stroff, strsize, get32(h));
        s->type = get32(h + 4);
        s->flags = get32(h + 8);
        s->off = get32(h + 16);
        s->size = get32(h + 20);
        s->align = get32(h + 32);
        s->order = order++;
        if (s->align & (s->align - 1))
            corrupt(o);
        if (!s->align)
            s->align = 1;
        if (s->align > PAGE || s->size > 0x40000000u)
            fatal("%s: unsupported section size or alignment", name);
        if (s->type != SHT_NOBITS)
            at(o, s->off, s->size);
        if (s->type == SHT_SYMTAB)
            symtab = i;
        classify(s);
    }

    if (symtab) {
        const unsigned char *h = shdrs + symtab * SHDR_SIZE, *str;
        uint32_t link = get32(h + 24), sstr, ssize;
        if (link >= o->nsec)
            corrupt(o);
        str = shdrs + link * SHDR_SIZE;
        sstr = get32(str + 16);
        ssize = get32(str + 20);
        at(o, sstr, ssize);
        first_global = get32(h + 28);
        o->nsym = o->sec[symtab].size / SYM_SIZE;
        o->sym = xmalloc(o->nsym * sizeof *o->sym);
        for (k = 1; k < o->nsym; k++) {
            const unsigned char *p = data + o->sec[symtab].off + k * SYM_SIZE;
            struct esym *s = &o->sym[k];
            s->name = string_at(o, sstr, ssize, get32(p));
            s->value = get32(p + 4);
            s->size = get32(p + 8);
            s->bind = p[12] >> 4;
            s->type = p[12] & 15;
            s->shndx = get16(p + 14);
            if (s->shndx < SHN_LORESERVE ? s->shndx >= o->nsec
                                         : s->shndx != SHN_ABS && s->shndx != SHN_COMMON)
                corrupt(o);
            if (k >= first_global && s->bind != STB_LOCAL)
                resolve(o, s);
        }
    }

    for (i = 0; i < o->nsec; i++) {
        const unsigned char *h = shdrs + i * SHDR_SIZE;
        uint32_t info = get32(h + 28), type = get32(h + 4);
        struct insec *s;
        if (type != SHT_RELA && type != SHT_REL)
            continue;
        if (info >= o->nsec)
            corrupt(o);
        s = &o->sec[info];
        if (s->out == OUT_NONE)
            continue;
        if (type == SHT_REL || s->type == SHT_NOBITS || s->rel)
            fatal("%s: unsupported relocation section", name);
        s->nrel = o->sec[i].size / RELA_SIZE;
        s->rel = xmalloc(s->nrel * sizeof *s->rel);
        for (k = 0; k < s->nrel; k++) {
            const unsigned char *p = data + o->sec[i].off + k * RELA_SIZE;
            s->rel[k].off = get32(p);
            s->rel[k].sym = get32(p + 4) >> 8;
            s->rel[k].type = get32(p + 4) & 255;
            s->rel[k].addend = get32(p + 8);
            s->rel[k].order = k;
            if (s->rel[k].sym >= o->nsym)
                corrupt(o);
        }
        if (s->nrel)
            qsort(s->rel, s->nrel, sizeof *s->rel, rela_cmp);
    }

    VEC_PUSH(objects, nobjects, capobjects);
    objects[nobjects++] = o;
}

/* Pull in the members that define currently undefined symbols. Returns how many. */
int add_archive(const char *path, const unsigned char *data, uint32_t size)
{
    const unsigned char *index, *names = 0;
    const char *sym;
    uint32_t isize = 0, nsyms, i, off, names_size = 0, symbytes;
    int added = 0, progress = 1;
    static uint32_t *loaded;      /* (archive, member offset) pairs already taken */
    static const unsigned char **loaded_from;
    static int nloaded, caploaded, caploaded_from;

    if (size == AR_MAGIC_LEN)
        return 0;
    if (size < AR_MAGIC_LEN + AR_HDR_SIZE || !ar_member_size(data + AR_MAGIC_LEN, &isize) ||
        isize > size - AR_MAGIC_LEN - AR_HDR_SIZE)
        fatal("%s: malformed archive", path);
    if (memcmp(data + AR_MAGIC_LEN, "/               ", 16))
        fatal("%s: archive has no symbol index (create it with nar rcs)", path);
    index = data + AR_MAGIC_LEN + AR_HDR_SIZE;
    /* The long-name table, if present, follows the index. */
    off = AR_MAGIC_LEN + AR_HDR_SIZE + isize + (isize & 1);
    if (off + AR_HDR_SIZE <= size && !memcmp(data + off, "//", 2)) {
        if (!ar_member_size(data + off, &names_size) || names_size > size - off - AR_HDR_SIZE)
            fatal("%s: malformed archive", path);
        names = data + off + AR_HDR_SIZE;
    }
    if (isize < 4)
        fatal("%s: malformed archive index", path);
    nsyms = get32be(index);
    if (nsyms > (isize - 4) / 4)
        fatal("%s: malformed archive index", path);
    symbytes = isize - 4 - 4 * nsyms;

    while (progress) {
        progress = 0;
        sym = (const char *)index + 4 + 4 * nsyms;
        for (i = 0; i < nsyms; i++) {
            const char *end = memchr(sym, 0, symbytes - (uint32_t)(sym - (const char *)index -
                                                                  4 - 4 * nsyms));
            struct global *g;
            uint32_t member, msize = 0;
            int k, seen = 0, len = 0;
            char hname[17], *full;
            const char *mname;

            if (!end)
                fatal("%s: malformed archive index", path);
            g = global_get(sym);
            sym = end + 1;
            if (g->state != G_UNDEF)
                continue;
            member = get32be(index + 4 + 4 * i);
            for (k = 0; k < nloaded && !seen; k++)
                seen = loaded_from[k] == data && loaded[k] == member;
            if (seen)
                continue;
            if (member > size || size - member < AR_HDR_SIZE ||
                !ar_member_size(data + member, &msize) || msize > size - member - AR_HDR_SIZE)
                fatal("%s: malformed archive member", path);
            VEC_PUSH(loaded, nloaded, caploaded);
            VEC_PUSH(loaded_from, nloaded, caploaded_from);
            loaded[nloaded] = member;
            loaded_from[nloaded] = data;
            nloaded++;

            memcpy(hname, data + member, 16);
            hname[16] = '\0';
            mname = hname;
            if (hname[0] == '/' && names) {
                uint32_t n = (uint32_t)strtoul(hname + 1, NULL, 10);
                if (n >= names_size)
                    fatal("%s: malformed archive name", path);
                mname = (const char *)names + n;
                while (n + (uint32_t)len < names_size && mname[len] != '/' && mname[len] != '\n')
                    len++;
            } else {
                while (len < 16 && hname[len] != '/')
                    len++;
            }
            full = xmalloc(strlen(path) + (size_t)len + 3);
            sprintf(full, "%s(%.*s)", path, len, mname);
            add_object(full, data + member + AR_HDR_SIZE, msize);
            added++;
            progress = 1;
        }
    }
    return added;
}
