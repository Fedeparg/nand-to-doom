/* memory functions. Built with -fno-tree-loop-distribute-patterns so that the
 * loops are not turned back into calls to these same functions. */
#include <string.h>
#include <stdint.h>

#define WSIZE sizeof(uint32_t)
#define MISALIGN(p) ((uintptr_t)(p) & (WSIZE - 1))

void *memcpy(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;

    if (MISALIGN(d) == MISALIGN(s)) {
        while (n && MISALIGN(d)) {
            *d++ = *s++;
            n--;
        }
        while (n >= 4 * WSIZE) {
            uint32_t *dw = (uint32_t *)(void *)d;
            const uint32_t *sw = (const uint32_t *)(const void *)s;
            uint32_t a = sw[0], b = sw[1], c = sw[2], e = sw[3];
            dw[0] = a;
            dw[1] = b;
            dw[2] = c;
            dw[3] = e;
            d += 4 * WSIZE;
            s += 4 * WSIZE;
            n -= 4 * WSIZE;
        }
        while (n >= WSIZE) {
            *(uint32_t *)(void *)d = *(const uint32_t *)(const void *)s;
            d += WSIZE;
            s += WSIZE;
            n -= WSIZE;
        }
    }
    while (n--)
        *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;

    if ((uintptr_t)d - (uintptr_t)s >= n)
        return memcpy(dst, src, n); /* forward copy is safe */
    d += n;
    s += n;
    if (MISALIGN(d) == MISALIGN(s)) {
        while (n && MISALIGN(d)) {
            *--d = *--s;
            n--;
        }
        while (n >= WSIZE) {
            d -= WSIZE;
            s -= WSIZE;
            n -= WSIZE;
            *(uint32_t *)(void *)d = *(const uint32_t *)(const void *)s;
        }
    }
    while (n--)
        *--d = *--s;
    return dst;
}

void *memset(void *p, int c, size_t n)
{
    unsigned char *d = p;

    while (n && MISALIGN(d)) {
        *d++ = (unsigned char)c;
        n--;
    }
    if (n >= WSIZE) {
        uint32_t w = (unsigned char)c * 0x01010101U;
        while (n >= 8 * WSIZE) {
            uint32_t *dw = (uint32_t *)(void *)d;
            dw[0] = w;
            dw[1] = w;
            dw[2] = w;
            dw[3] = w;
            dw[4] = w;
            dw[5] = w;
            dw[6] = w;
            dw[7] = w;
            d += 8 * WSIZE;
            n -= 8 * WSIZE;
        }
        while (n >= WSIZE) {
            *(uint32_t *)(void *)d = w;
            d += WSIZE;
            n -= WSIZE;
        }
    }
    while (n--)
        *d++ = (unsigned char)c;
    return p;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;

    for (; n; n--, x++, y++)
        if (*x != *y)
            return *x - *y;
    return 0;
}

void *memchr(const void *s, int c, size_t n)
{
    const unsigned char *p = s;

    for (; n; n--, p++)
        if (*p == (unsigned char)c)
            return (void *)p;
    return NULL;
}
