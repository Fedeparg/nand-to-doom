/* Internal: the printf and scanf engines, independent of FILE. */
#ifndef N2D_FORMAT_H
#define N2D_FORMAT_H
#include <stddef.h>
#include <stdarg.h>
#include <stdint.h>

struct __sink {
    void (*write)(struct __sink *self, const char *p, size_t n);
    size_t count;           /* characters produced so far */
};

/* Returns the number of characters produced, or -1. */
int __vformat(struct __sink *out, const char *fmt, va_list ap);

struct __source {
    int (*get)(struct __source *self);             /* next character or -1 */
    void (*unget)(struct __source *self, int c);   /* at most one */
};

int __vscan(struct __source *in, const char *fmt, va_list ap);

/* v / d for d in 2..65535 without a 64-bit division helper. */
static inline uint64_t __udivmod16(uint64_t v, uint32_t d, uint32_t *rem)
{
    uint64_t q = 0;
    uint32_t r = 0;
    int i;

    for (i = 48; i >= 0; i -= 16) {
        uint32_t cur = (r << 16) | (uint32_t)((v >> i) & 0xffff);
        q = (q << 16) | (cur / d);
        r = cur % d;
    }
    *rem = r;
    return q;
}
#endif
