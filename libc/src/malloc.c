/* Heap allocator: boundary tags, segregated free lists, immediate coalescing,
 * memory from sbrk.
 *
 * A chunk is [prev_size][size|flags][payload...]; prev_size is meaningful only
 * while the previous chunk is free, and free chunks keep their list links in
 * the payload. Payloads are 16-byte aligned and sizes are multiples of 16.
 * `top` is the unused space at the end of the newest segment; it is never in a
 * free list and is always at least MINCHUNK long, so that it can become the
 * end marker of its segment if the next sbrk is not contiguous. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>
#include <errno.h>
#include <unistd.h>

struct chunk {
    size_t prev_size;
    size_t size;
    struct chunk *fd, *bk;      /* free chunks only */
};

#define ALIGN ((size_t)16)
#define HDR (2 * sizeof(size_t))
#define ROUND(n, a) (((n) + (a) - 1) & ~((a) - 1))
#define MINCHUNK ROUND(sizeof(struct chunk), ALIGN)
#define INUSE ((size_t)1)
#define PINUSE ((size_t)2)
#define SIZE(c) ((c)->size & ~(size_t)15)
#define AT(c, off) ((struct chunk *)(void *)((char *)(c) + (off)))
#define MEM(c) ((void *)((char *)(c) + HDR))
#define CHUNK(p) ((struct chunk *)(void *)((char *)(p) - HDR))

#define NBINS 64
#define SMALL 512
#define PAGE ((size_t)4096)
#define TRIM_AT ((size_t)256 * 1024)
#define MAXREQ ((size_t)0x7fff0000)

static struct chunk *bins[NBINS];
static struct chunk *top;
static char *top_end;

static int bin_index(size_t size)
{
    int i = SMALL / 16;
    size_t s;

    if (size < SMALL)
        return (int)(size / 16);
    for (s = size / SMALL; s > 1 && i < NBINS - 1; s >>= 1)
        i++;
    return i;
}

static void bin_remove(struct chunk *c)
{
    if (c->bk)
        c->bk->fd = c->fd;
    else
        bins[bin_index(SIZE(c))] = c->fd;
    if (c->fd)
        c->fd->bk = c->bk;
}

/* c is free, its neighbours are in use; PINUSE of c is already right. */
static void bin_insert(struct chunk *c, size_t size)
{
    int i = bin_index(size);
    struct chunk *next = AT(c, size);

    c->size = size | (c->size & PINUSE);
    next->prev_size = size;
    next->size &= ~PINUSE;
    c->bk = NULL;
    c->fd = bins[i];
    if (c->fd)
        c->fd->bk = c;
    bins[i] = c;
}

/* Turn an in-use chunk into free space, merging with its neighbours. */
static void release(struct chunk *c)
{
    size_t size = SIZE(c);
    struct chunk *next = AT(c, size);

    if (!(c->size & PINUSE)) {
        struct chunk *prev = AT(c, -(ptrdiff_t)c->prev_size);
        bin_remove(prev);
        size += SIZE(prev);
        c = prev;
    }
    if (next == top) {
        size += SIZE(top);
        top = c;
        top->size = size | INUSE | (c->size & PINUSE);
        return;
    }
    if (!(next->size & INUSE)) {
        bin_remove(next);
        size += SIZE(next);
    }
    c->size &= PINUSE;
    bin_insert(c, size);
}

/* Give in-use chunk c exactly `need` bytes if the rest can be a chunk. */
static void split(struct chunk *c, size_t need)
{
    size_t size = SIZE(c);

    if (size - need >= MINCHUNK) {
        struct chunk *rest = AT(c, need);
        c->size = need | INUSE | (c->size & PINUSE);
        rest->size = (size - need) | INUSE | PINUSE;
        release(rest);
    }
}

/* The old top stays behind a new, non-contiguous segment. */
static void retire_top(void)
{
    size_t size = SIZE(top);

    if (size >= 2 * MINCHUNK) {
        struct chunk *end = AT(top, size - MINCHUNK);
        size_t flags = top->size & PINUSE;
        end->size = MINCHUNK | INUSE;
        top->size = flags;
        bin_insert(top, size - MINCHUNK);
    }
    /* else the whole of it stays marked in use */
}

/* Make top at least need + MINCHUNK long. */
static int grow(size_t need)
{
    while (!top || SIZE(top) < need + MINCHUNK) {
        size_t request = ROUND(need + MINCHUNK + 2 * ALIGN, PAGE);
        char *p = sbrk((ptrdiff_t)request);

        if (p == (char *)-1) {
            errno = ENOMEM;
            return -1;
        }
        if (top && p == top_end) {
            top->size += request;
            top_end += request;
        } else {
            size_t skip = (size_t)(0 - ((uintptr_t)p + HDR)) & (ALIGN - 1);
            if (top)
                retire_top();
            top = (struct chunk *)(void *)(p + skip);
            top->size = ((request - skip) & ~(ALIGN - 1)) | INUSE | PINUSE;
            top_end = p + request;
        }
    }
    return 0;
}

static size_t request_size(size_t n)
{
    size_t need = ROUND(n + HDR, ALIGN);
    return need < MINCHUNK ? MINCHUNK : need;
}

void *malloc(size_t n)
{
    size_t need;
    struct chunk *c;
    int i;

    if (n > MAXREQ) {
        errno = ENOMEM;
        return NULL;
    }
    need = request_size(n);
    for (i = bin_index(need); i < NBINS; i++) {
        for (c = bins[i]; c; c = c->fd) {
            if (SIZE(c) >= need) {
                bin_remove(c);
                c->size |= INUSE;
                AT(c, SIZE(c))->size |= PINUSE;
                split(c, need);
                return MEM(c);
            }
        }
    }
    if (grow(need))
        return NULL;
    c = top;
    top = AT(c, need);
    top->size = (SIZE(c) - need) | INUSE | PINUSE;
    c->size = need | INUSE | (c->size & PINUSE);
    return MEM(c);
}

/* Return most of a large top to the system, if nobody else moved the break. */
static void trim(void)
{
    if (top && SIZE(top) >= TRIM_AT && sbrk(0) == (void *)top_end) {
        size_t excess = (SIZE(top) - TRIM_AT / 4) & ~(PAGE - 1);
        if (sbrk(-(ptrdiff_t)excess) != (void *)-1) {
            top->size -= excess;
            top_end -= excess;
        }
    }
}

void free(void *p)
{
    if (!p)
        return;
    release(CHUNK(p));
    trim();
}

void *calloc(size_t n, size_t size)
{
    size_t total = n * size;
    void *p;

    if (size && n > (size_t)-1 / size) {
        errno = ENOMEM;
        return NULL;
    }
    p = malloc(total);
    if (p)
        memset(p, 0, total);
    return p;
}

void *realloc(void *p, size_t n)
{
    struct chunk *c, *next;
    size_t need, size;
    void *q;

    if (!p)
        return malloc(n);
    if (!n) {
        free(p);
        return NULL;
    }
    if (n > MAXREQ) {
        errno = ENOMEM;
        return NULL;
    }
    need = request_size(n);
    c = CHUNK(p);
    size = SIZE(c);
    next = AT(c, size);
    if (size < need && next == top) {
        size_t extra = need - size;
        if (SIZE(top) >= extra + MINCHUNK || (!grow(extra) && next == top)) {
            struct chunk *t = AT(c, need);
            t->size = (SIZE(top) - extra) | INUSE | PINUSE;
            top = t;
            c->size = need | INUSE | (c->size & PINUSE);
            return p;
        }
        next = AT(c, size);     /* grow() may have retired the old top */
    }
    if (size < need && next != top && !(next->size & INUSE) && size + SIZE(next) >= need) {
        bin_remove(next);
        size += SIZE(next);
        c->size = size | INUSE | (c->size & PINUSE);
        AT(c, size)->size |= PINUSE;
    }
    if (size >= need) {
        split(c, need);
        return p;
    }
    q = malloc(n);
    if (!q)
        return NULL;
    memcpy(q, p, size - HDR);
    free(p);
    return q;
}

/* Consistency check of the free lists (used by the tests). Returns 0 if sane. */
int __malloc_check(void)
{
    int i;

    for (i = 0; i < NBINS; i++) {
        struct chunk *c, *prev = NULL;
        for (c = bins[i]; c; prev = c, c = c->fd) {
            size_t size = SIZE(c);
            struct chunk *next = AT(c, size);
            if (c->bk != prev || (c->size & INUSE) || size < MINCHUNK)
                return 1;
            if (bin_index(size) != i || ((uintptr_t)MEM(c) & (ALIGN - 1)))
                return 2;
            if (!(c->size & PINUSE))
                return 3;       /* two adjacent free chunks */
            if (next == top || !(next->size & INUSE) || (next->size & PINUSE))
                return 4;
            if (next->prev_size != size)
                return 5;
        }
    }
    if (top && (SIZE(top) < MINCHUNK || (char *)top + SIZE(top) > top_end))
        return 6;
    return 0;
}
