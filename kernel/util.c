#include "kernel.h"

u32 str_len(const char *s)
{
    u32 n = 0;
    while (s[n]) n++;
    return n;
}

int str_eq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

void str_copy(char *d, const char *s, u32 size)
{
    u32 i = 0;
    while (i + 1 < size && s[i]) {
        d[i] = s[i];
        i++;
    }
    d[i] = 0;
}

/* 64/32 division: hardware division for the high word, then one bit at a time. */
u64 div64_32(u64 n, u32 d, u32 *rem)
{
    u32 hi = (u32)(n >> 32), lo = (u32)n;
    u32 qh = hi / d, r = hi % d, ql = 0;
    int i;

    if (r == 0) {
        ql = lo / d;
        r = lo % d;
    } else {
        for (i = 0; i < 32; i++) {
            u32 carry = r >> 31;
            r = (r << 1) | (lo >> 31);
            lo <<= 1;
            ql <<= 1;
            if (carry || r >= d) {
                r -= d;
                ql |= 1;
            }
        }
    }
    if (rem) *rem = r;
    return ((u64)qh << 32) | ql;
}
