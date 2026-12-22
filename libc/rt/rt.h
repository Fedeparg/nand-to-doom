/* Internal types and helpers of the runtime. Self-contained: no libc headers.
 * The helpers here use 32-bit operations only. */
#ifndef N2D_RT_H
#define N2D_RT_H

#include "rt_api.h"

typedef unsigned int u32;
typedef int s32;
typedef unsigned long long u64;
typedef long long s64;

typedef char rt_width_check[(sizeof(u32) == 4 && sizeof(u64) == 8) ? 1 : -1];

/* A 64-bit value as two halves (little-endian, like the target and the host). */
typedef union {
    u64 w;
    struct {
        u32 lo;
        u32 hi;
    } s;
} rt_dw;

/* Count leading zeros; 32 for x == 0. */
static inline int rt_clz32(u32 x)
{
    int n = 0;
    if (x == 0)
        return 32;
    if (!(x & 0xFFFF0000u)) { n += 16; x <<= 16; }
    if (!(x & 0xFF000000u)) { n += 8; x <<= 8; }
    if (!(x & 0xF0000000u)) { n += 4; x <<= 4; }
    if (!(x & 0xC0000000u)) { n += 2; x <<= 2; }
    if (!(x & 0x80000000u)) n += 1;
    return n;
}

#endif
