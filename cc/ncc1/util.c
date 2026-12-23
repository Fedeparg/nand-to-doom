/* Memory arenas, growable buffers, interned names, diagnostics. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ncc1.h"

struct arena perm, fnmem, bemem, tmpmem;

/* ---- memory ----------------------------------------------------------- */

struct chunk {
    struct chunk *next;
    size_t size, used;
    uint64_t align;             /* the data follows this header */
};

#define CHUNK_SIZE 65536u

static size_t total_memory;

void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p)
        fatal("out of memory");
    return p;
}

void *xrealloc(void *p, size_t n)
{
    p = realloc(p, n ? n : 1);
    if (!p)
        fatal("out of memory");
    return p;
}

size_t memory_used(void)
{
    return total_memory;
}

/* n is a multiple of 8. A good part of the compiler's time goes here. */
static void clear(void *p, size_t n)
{
    uint32_t *w = p;

    for (; n >= 32; n -= 32, w += 8)
        w[0] = w[1] = w[2] = w[3] = w[4] = w[5] = w[6] = w[7] = 0;
    for (; n > 0; n -= 8, w += 2)
        w[0] = w[1] = 0;
}

void *arena_alloc(struct arena *a, size_t n)
{
    struct chunk *c = a->chunks;
    unsigned char *p;

    n = (n + 7) & ~(size_t)7;
    if (!c || c->size - c->used < n) {
        if (n <= CHUNK_SIZE && a->spare) {
            c = a->spare;
            a->spare = c->next;
        } else {
            size_t size = n > CHUNK_SIZE ? n : CHUNK_SIZE;
            c = xmalloc(sizeof *c + size);
            c->size = size;
            total_memory += size;
        }
        c->used = 0;
        c->next = a->chunks;
        a->chunks = c;
    }
    p = (unsigned char *)(c + 1) + c->used;
    c->used += n;
    clear(p, n);
    return p;
}

void arena_reset(struct arena *a)
{
    struct chunk *c = a->chunks, *n;

    for (; c; c = n) {
        n = c->next;
        if (c->size == CHUNK_SIZE) {
            c->next = a->spare;
            a->spare = c;
        } else {
            total_memory -= c->size;
            free(c);
        }
    }
    a->chunks = NULL;
}

/* ---- buffers ---------------------------------------------------------- */

void buf_need(struct buf *b, size_t extra)
{
    if (b->cap - b->len < extra) {
        size_t cap = b->cap ? b->cap : 256;
        while (cap - b->len < extra)
            cap += cap / 2;
        b->p = xrealloc(b->p, cap);
        b->cap = cap;
    }
}

void buf_putc(struct buf *b, int c)
{
    if (b->len == b->cap)
        buf_need(b, 1);
    b->p[b->len++] = (unsigned char)c;
}

void buf_mem(struct buf *b, const void *p, size_t n)
{
    if (n) {
        buf_need(b, n);
        memcpy(b->p + b->len, p, n);
        b->len += n;
    }
}

void buf_puts(struct buf *b, const char *s)
{
    buf_mem(b, s, strlen(s));
}

static void put_num(struct buf *b, uint32_t v, unsigned base)
{
    char t[12];
    int i = 0;

    do {
        t[i++] = "0123456789abcdef"[v % base];
        v /= base;
    } while (v);
    while (i > 0)
        buf_putc(b, t[--i]);
}

void buf_vfmt(struct buf *b, const char *fmt, va_list ap)
{
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            buf_putc(b, *fmt);
            continue;
        }
        switch (*++fmt) {
        case 's':
            buf_puts(b, va_arg(ap, const char *));
            break;
        case 'c':
            buf_putc(b, va_arg(ap, int));
            break;
        case 'd': {
            int v = va_arg(ap, int);
            if (v < 0) {
                buf_putc(b, '-');
                put_num(b, 0u - (uint32_t)v, 10);
            } else {
                put_num(b, (uint32_t)v, 10);
            }
            break;
        }
        case 'u':
            put_num(b, va_arg(ap, unsigned), 10);
            break;
        case 'x':
            put_num(b, va_arg(ap, unsigned), 16);
            break;
        default:
            buf_putc(b, *fmt);
            break;
        }
    }
}

void buf_fmt(struct buf *b, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    buf_vfmt(b, fmt, ap);
    va_end(ap);
}

/* ---- names ------------------------------------------------------------ */

static struct name **htab;
static uint32_t hsize, hcount;

static void grow_names(void)
{
    uint32_t n = hsize ? hsize * 2 : 1024, i;
    struct name **t = xmalloc(n * sizeof *t);

    for (i = 0; i < n; i++)
        t[i] = NULL;
    for (i = 0; i < hsize; i++) {
        struct name *p = htab[i], *q;
        for (; p; p = q) {
            q = p->hnext;
            p->hnext = t[p->hash & (n - 1)];
            t[p->hash & (n - 1)] = p;
        }
    }
    free(htab);
    htab = t;
    hsize = n;
}

struct name *intern(const char *s, size_t len)
{
    uint32_t h = 2166136261u;
    size_t i;
    struct name *p;

    for (i = 0; i < len; i++)
        h = (h ^ (unsigned char)s[i]) * 16777619u;
    if (hcount >= hsize)
        grow_names();
    for (p = htab[h & (hsize - 1)]; p; p = p->hnext)
        if (p->hash == h && (size_t)p->len == len && memcmp(p->text, s, len) == 0)
            return p;
    p = arena_alloc(&perm, sizeof *p + len);
    memcpy(p->text, s, len);
    p->len = (int)len;
    p->hash = h;
    p->hnext = htab[h & (hsize - 1)];
    htab[h & (hsize - 1)] = p;
    hcount++;
    return p;
}

struct name *intern_s(const char *s)
{
    return intern(s, strlen(s));
}

/* ---- diagnostics ------------------------------------------------------ */

int nerrors;
int opt_warn = 1;

static const char **files;
static int nfiles, capfiles;

int file_index(const char *name)
{
    int i;
    char *copy;

    for (i = nfiles - 1; i >= 0; i--)
        if (strcmp(files[i], name) == 0)
            return i;
    if (nfiles >= 4095)
        return 0;
    if (nfiles == capfiles) {
        capfiles = capfiles ? capfiles * 2 : 32;
        files = xrealloc(files, (size_t)capfiles * sizeof *files);
    }
    copy = xmalloc(strlen(name) + 1);
    strcpy(copy, name);
    files[nfiles] = copy;
    return nfiles++;
}

static void report(loc_t loc, const char *kind, const char *fmt, va_list ap)
{
    struct buf b;

    b.p = NULL;
    b.len = b.cap = 0;
    if (loc) {
        uint32_t f = loc >> 20;
        buf_fmt(&b, "%s:%u: ", f < (uint32_t)nfiles ? files[f] : "?", (unsigned)(loc & MAX_LINE));
    } else {
        buf_puts(&b, "ncc1: ");
    }
    buf_puts(&b, kind);
    buf_vfmt(&b, fmt, ap);
    buf_putc(&b, '\n');
    fwrite(b.p, 1, b.len, stderr);
    free(b.p);
}

void error_at(loc_t loc, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    report(loc, "error: ", fmt, ap);
    va_end(ap);
    if (++nerrors >= 20)
        fatal("too many errors");
}

void fatal_at(loc_t loc, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    report(loc, "error: ", fmt, ap);
    va_end(ap);
    exit(1);
}

int nest_depth;

void nest_in(loc_t loc)
{
    if (++nest_depth > MAX_NESTING)
        fatal_at(loc, "nested too deeply (more than %d levels)", MAX_NESTING);
}

void fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    report(0, "error: ", fmt, ap);
    va_end(ap);
    exit(1);
}

void warn_at(loc_t loc, const char *fmt, ...)
{
    va_list ap;

    if (!opt_warn)
        return;
    va_start(ap, fmt);
    report(loc, "warning: ", fmt, ap);
    va_end(ap);
}

void ice(const char *what)
{
    fatal("internal compiler error: %s", what);
}
