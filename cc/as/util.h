/* Small allocation and buffer helpers shared by the binary tools. */
#ifndef N2D_BINUTILS_UTIL_H
#define N2D_BINUTILS_UTIL_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "elf.h"

static inline void die_oom(void)
{
    fprintf(stderr, "out of memory\n");
    exit(1);
}

static inline void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p)
        die_oom();
    memset(p, 0, n ? n : 1);
    return p;
}

static inline void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q)
        die_oom();
    return q;
}

/* Append room for one element to a dynamic array. */
#define VEC_PUSH(arr, n, cap)                                                   \
    do {                                                                        \
        if ((n) == (cap)) {                                                     \
            (cap) = (cap) ? (cap) * 2 : 16;                                     \
            (arr) = xrealloc((arr), (size_t)(cap) * sizeof *(arr));             \
        }                                                                       \
    } while (0)

static inline char *xstrndup(const char *s, size_t n)
{
    char *p = xmalloc(n + 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

static inline char *xstrdup(const char *s)
{
    return xstrndup(s, strlen(s));
}

struct buf {
    unsigned char *p;
    uint32_t len, cap;
};

static inline void buf_add(struct buf *b, const void *data, uint32_t n)
{
    if (!n)
        return;
    if (b->len + n > b->cap) {
        while (b->len + n > b->cap)
            b->cap = b->cap ? b->cap * 2 : 256;
        b->p = xrealloc(b->p, b->cap);
    }
    if (data)
        memcpy(b->p + b->len, data, n);
    else
        memset(b->p + b->len, 0, n);
    b->len += n;
}

static inline void buf_byte(struct buf *b, unsigned v)
{
    unsigned char c = (unsigned char)v;
    buf_add(b, &c, 1);
}

static inline void buf_u16(struct buf *b, uint32_t v)
{
    unsigned char t[2];
    put16(t, v);
    buf_add(b, t, 2);
}

static inline void buf_u32(struct buf *b, uint32_t v)
{
    unsigned char t[4];
    put32(t, v);
    buf_add(b, t, 4);
}

static inline void buf_align(struct buf *b, uint32_t a)
{
    while (a > 1 && b->len % a)
        buf_byte(b, 0);
}

/* Append a NUL-terminated string to a string table, returning its offset. */
static inline uint32_t buf_str(struct buf *b, const char *s)
{
    uint32_t off;
    if (!b->len)
        buf_byte(b, 0);
    if (!*s)
        return 0;
    off = b->len;
    buf_add(b, s, (uint32_t)strlen(s) + 1);
    return off;
}

static inline void buf_shdr(struct buf *b, uint32_t name, uint32_t type, uint32_t flags,
                            uint32_t addr, uint32_t off, uint32_t size, uint32_t link,
                            uint32_t info, uint32_t align, uint32_t entsize)
{
    buf_u32(b, name);
    buf_u32(b, type);
    buf_u32(b, flags);
    buf_u32(b, addr);
    buf_u32(b, off);
    buf_u32(b, size);
    buf_u32(b, link);
    buf_u32(b, info);
    buf_u32(b, align);
    buf_u32(b, entsize);
}

static inline void buf_sym(struct buf *b, uint32_t name, uint32_t value, uint32_t size,
                           int bind, int type, int other, uint32_t shndx)
{
    buf_u32(b, name);
    buf_u32(b, value);
    buf_u32(b, size);
    buf_byte(b, (unsigned)((bind << 4) | (type & 15)));
    buf_byte(b, (unsigned)other);
    buf_u16(b, shndx);
}

/* Read a whole file; returns NULL if it cannot be opened or read. A NUL is appended. */
static inline unsigned char *read_file(const char *path, uint32_t *size)
{
    FILE *f = fopen(path, "rb");
    struct buf b = {0, 0, 0};
    unsigned char tmp[4096];
    size_t n;
    if (!f)
        return NULL;
    while ((n = fread(tmp, 1, sizeof tmp, f)) > 0)
        buf_add(&b, tmp, (uint32_t)n);
    if (ferror(f)) {
        fclose(f);
        free(b.p);
        return NULL;
    }
    fclose(f);
    *size = b.len;
    buf_byte(&b, 0);
    return b.p;
}

static inline int write_file(const char *path, const void *data, uint32_t size)
{
    FILE *f = fopen(path, "wb");
    int ok;
    if (!f)
        return 0;
    ok = fwrite(data, 1, size, f) == size;
    if (fclose(f))
        ok = 0;
    if (!ok)
        remove(path);
    return ok;
}

#endif
