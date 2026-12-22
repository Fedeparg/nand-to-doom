/* Bit counting and byte swapping.
 * Relies on the compiler to inline: 32-bit operations only (including
 * multiply), plus copying 64-bit values through memory/registers.
 * Written so that GCC does not recognise an idiom and call the function being
 * defined; test/callgraph.sh checks that on the target objects. */
#include "rt.h"

static inline int popcount32(u32 x)
{
    x = x - ((x >> 1) & 0x55555555u);
    x = (x & 0x33333333u) + ((x >> 2) & 0x33333333u);
    x = (x + (x >> 4)) & 0x0F0F0F0Fu;
    return (int)((x * 0x01010101u) >> 24);
}

static inline u32 swap32(u32 x)
{
    return (x << 24) | ((x & 0xFF00u) << 8) | ((x >> 8) & 0xFF00u) | (x >> 24);
}

/* Trailing zeros; 32 for x == 0. */
static inline int ctz32(u32 x)
{
    return x ? 31 - rt_clz32(x & (0u - x)) : 32;
}

int __clzsi2(u32 a) { return rt_clz32(a); }
int __ctzsi2(u32 a) { return ctz32(a); }
int __popcountsi2(u32 a) { return popcount32(a); }
int __ffssi2(u32 a) { return a ? ctz32(a) + 1 : 0; }
u32 __bswapsi2(u32 a) { return swap32(a); }

int __paritysi2(u32 a)
{
    a ^= a >> 16;
    a ^= a >> 8;
    a ^= a >> 4;
    return (int)((0x6996u >> (a & 15u)) & 1u);
}

int __clzdi2(unsigned long long a)
{
    rt_dw x;
    x.w = a;
    return x.s.hi ? rt_clz32(x.s.hi) : 32 + rt_clz32(x.s.lo);
}

int __ctzdi2(unsigned long long a)
{
    rt_dw x;
    x.w = a;
    return x.s.lo ? ctz32(x.s.lo) : 32 + ctz32(x.s.hi);
}

int __popcountdi2(unsigned long long a)
{
    rt_dw x;
    x.w = a;
    return popcount32(x.s.lo) + popcount32(x.s.hi);
}

int __ffsdi2(unsigned long long a)
{
    rt_dw x;
    x.w = a;
    if (x.s.lo)
        return ctz32(x.s.lo) + 1;
    return x.s.hi ? ctz32(x.s.hi) + 33 : 0;
}

unsigned long long __bswapdi2(unsigned long long a)
{
    rt_dw x, y;
    x.w = a;
    y.s.lo = swap32(x.s.hi);
    y.s.hi = swap32(x.s.lo);
    return y.w;
}
