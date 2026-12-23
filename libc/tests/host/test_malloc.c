/* Random allocation traffic with content and invariant checks. */
#include "t.h"

void *n2d_malloc(size_t);
void *n2d_calloc(size_t, size_t);
void *n2d_realloc(void *, size_t);
void n2d_free(void *);
void *n2d_sbrk(ptrdiff_t);
int n2d___malloc_check(void);

#define SLOTS 400
static struct { unsigned char *p; size_t n; unsigned char tag; } slot[SLOTS];

static size_t rsize(void)
{
    switch (rn(20)) {
    case 0: return rn(100000);
    case 1: return rn(5000);
    case 2: return 0;
    case 3: return rn(2) ? 512 - rn(40) : 4096 - rn(40);
    default: return rn(200);
    }
}

static int filled(const unsigned char *p, size_t n, unsigned char tag)
{
    size_t i;
    for (i = 0; i < n; i++)
        if (p[i] != (unsigned char)(tag + i))
            return 0;
    return 1;
}

static void fill(unsigned char *p, size_t n, unsigned char tag)
{
    size_t i;
    for (i = 0; i < n; i++)
        p[i] = (unsigned char)(tag + i);
}

int main(int argc, char **argv)
{
    long it;
    int i, round;
    char *low, *high;
    T_INIT();

    CHECK(n2d_malloc((size_t)-1) == NULL && n2d_errno == ENOMEM, "huge malloc");
    CHECK(n2d_calloc((size_t)1 << 40, (size_t)1 << 40) == NULL, "calloc overflow");
    CHECK(n2d_malloc(128UL << 20) == NULL, "arena exhaustion");
    n2d_free(NULL);

    for (it = 0; it < 30000 * t_scale; it++) {
        unsigned k = rn(SLOTS), op = rn(10);
        size_t n = rsize();
        if (slot[k].p)
            CHECK(filled(slot[k].p, slot[k].n, slot[k].tag), "content of slot %u", k);
        if (!slot[k].p) {
            slot[k].p = op == 0 ? n2d_calloc(n, 1) : n2d_malloc(n);
            CHECK(slot[k].p != NULL, "malloc %zu", n);
            if (!slot[k].p)
                break;
            if (op == 0)
                for (i = 0; (size_t)i < n; i++)
                    CHECK(!slot[k].p[i], "calloc not zero");
        } else if (op < 4) {
            unsigned char *q = n2d_realloc(slot[k].p, n);
            if (!n) {
                CHECK(!q, "realloc 0");
                slot[k].p = NULL;
                continue;
            }
            CHECK(q != NULL, "realloc %zu", n);
            if (!q)
                break;
            CHECK(filled(q, n < slot[k].n ? n : slot[k].n, slot[k].tag), "realloc kept content");
            slot[k].p = q;
        } else {
            n2d_free(slot[k].p);
            slot[k].p = NULL;
            continue;
        }
        CHECK(((uintptr_t)slot[k].p & 15) == 0, "alignment");
        slot[k].n = n;
        slot[k].tag = (unsigned char)rnd();
        fill(slot[k].p, n, slot[k].tag);
        if (rn(500) == 0)
            n2d_sbrk((ptrdiff_t)rn(10000) + 1);  /* someone else moves the break */
        if (it % 97 == 0) {
            int r = n2d___malloc_check();
            CHECK(r == 0, "malloc_check %d at step %ld", r, it);
            if (r)
                break;
        }
    }
    for (i = 0; i < SLOTS; i++) {
        n2d_free(slot[i].p);
        slot[i].p = NULL;
    }
    CHECK(n2d___malloc_check() == 0, "check after freeing all");

    /* freed memory is reused and returned */
    low = n2d_sbrk(0);
    for (round = 0; round < 50; round++) {
        for (i = 0; i < 100; i++)
            slot[i].p = n2d_malloc(3000);
        for (i = 0; i < 100; i += 2)
            n2d_free(slot[i].p);
        for (i = 1; i < 100; i += 2)
            n2d_free(slot[i].p);
    }
    high = n2d_sbrk(0);
    CHECK(high - low < 1 << 20, "heap grew by %ld", (long)(high - low));
    {
        char *big = n2d_malloc(8 << 20), *peak = n2d_sbrk(0);
        n2d_free(big);
        CHECK((char *)n2d_sbrk(0) < peak - (7 << 20), "top not trimmed");
    }
    return t_done("malloc");
}
