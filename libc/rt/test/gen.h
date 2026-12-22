/* Host-only: random and directed operands for the runtime tests. */
#ifndef N2D_RT_GEN_H
#define N2D_RT_GEN_H

#include <float.h>
#include <stdint.h>
#include <string.h>

#if FLT_EVAL_METHOD != 0
#error "the reference needs IEEE single/double evaluation (no x87 excess precision)"
#endif

static uint64_t rng_state = 0x6E32645F72742121ull;

static inline uint64_t rnd(void) /* splitmix64 */
{
    uint64_t z = (rng_state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

static inline int rnd_in(int lo, int hi) /* inclusive */
{
    return lo + (int)(rnd() % (uint64_t)(hi - lo + 1));
}

static inline float f_of(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static inline uint32_t u_of(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline double d_of(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static inline uint64_t v_of(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }

/* A floating-point format described by its field widths. */
typedef struct { int frac; int emax; } fmt_t;
static const fmt_t F32 = { 23, 0xFF }, F64 = { 52, 0x7FF };

static inline uint64_t mk(fmt_t f, int sign, int e, uint64_t m)
{
    uint64_t s = (uint64_t)(sign & 1) << (f.frac == 23 ? 31 : 63);
    if (e < 0) e = 0;
    if (e > f.emax) e = f.emax;
    return s | ((uint64_t)e << f.frac) | (m & (((uint64_t)1 << f.frac) - 1));
}

static inline int exp_of(fmt_t f, uint64_t x) { return (int)(x >> f.frac) & f.emax; }

/* Significands that provoke carries, ties and near-ties. */
static inline uint64_t rnd_frac(fmt_t f)
{
    uint64_t m;
    switch (rnd() % 5) {
    case 0: return rnd();
    case 1: return ((uint64_t)1 << rnd_in(0, f.frac - 1)) | (uint64_t)(rnd() & 1);
    case 2: m = ~(uint64_t)0; m ^= (uint64_t)1 << rnd_in(0, f.frac - 1); return m;
    case 3: return rnd() & (rnd() & 1 ? 0xF : ~(uint64_t)0 << rnd_in(0, f.frac - 1));
    default: return (~(uint64_t)0 << rnd_in(0, f.frac - 1)) | (rnd() & 3);
    }
}

static inline uint64_t small_int(fmt_t f)
{
    int v = rnd_in(-1000, 1000);
    if (rnd() & 1) v = rnd_in(-16, 16);
    return f.frac == 23 ? u_of((float)v) : v_of((double)v);
}

/* An operand pair aimed at add/sub/mul/div/compare corner cases. */
static inline void fp_pair(fmt_t f, uint64_t *a, uint64_t *b)
{
    int bias = f.emax / 2, ea, eb;
    uint64_t mask = f.frac == 23 ? 0xFFFFFFFFull : ~(uint64_t)0;

    switch (rnd() % 8) {
    case 0: /* any bit patterns */
        *a = rnd() & mask;
        *b = rnd() & mask;
        return;
    case 1: /* near-equal exponents */
        ea = rnd_in(0, f.emax - 1);
        *a = mk(f, (int)rnd(), ea, rnd_frac(f));
        *b = mk(f, (int)rnd(), ea + rnd_in(-3, 3), rnd_frac(f));
        return;
    case 2: /* small integers */
        *a = small_int(f);
        *b = small_int(f);
        return;
    case 3: /* extreme exponents */
        ea = rnd() & 1 ? rnd_in(0, 3) : f.emax - rnd_in(0, 3);
        eb = rnd() % 3 == 0 ? rnd_in(0, 3) : rnd() & 1 ? f.emax - rnd_in(0, 3)
             : bias + rnd_in(-3, 3);
        *a = mk(f, (int)rnd(), ea, rnd_frac(f));
        *b = mk(f, (int)rnd(), eb, rnd_frac(f));
        break;
    case 4: /* alignment distances up to beyond the significand: ties */
        ea = rnd_in(0, f.emax - 1);
        *a = mk(f, (int)rnd(), ea, rnd_frac(f));
        *b = mk(f, (int)rnd(), ea - rnd_in(0, f.frac + 5), rnd_frac(f));
        break;
    case 5: /* product at the overflow / underflow boundary */
        ea = rnd_in(0, f.emax - 1);
        eb = (rnd() & 1 ? bias - rnd_in(-2, f.frac + 3) : bias + f.emax - 1) - ea
             + rnd_in(-2, 2);
        *a = mk(f, (int)rnd(), ea, rnd_frac(f));
        *b = mk(f, (int)rnd(), eb, rnd_frac(f));
        break;
    case 6: /* quotient at the overflow / underflow boundary */
        ea = rnd_in(0, f.emax - 1);
        eb = (rnd() & 1 ? ea + bias - rnd_in(-2, f.frac + 3) : ea - bias)
             + rnd_in(-2, 2);
        *a = mk(f, (int)rnd(), ea, rnd_frac(f));
        *b = mk(f, (int)rnd(), eb, rnd_frac(f));
        break;
    default: /* b within a few ulps of +-a */
        *a = rnd() & mask;
        *b = (*a + (uint64_t)(int64_t)rnd_in(-3, 3)) & mask;
        if (rnd() & 1)
            *b ^= mk(f, 1, 0, 0);
        return;
    }
    if (rnd() & 1) {
        uint64_t t = *a;
        *a = *b;
        *b = t;
    }
}

/* Directed values, both signs added by special(). */
static const uint32_t special32[] = {
    0x00000000, 0x00000001, 0x00000002, 0x00000003, 0x003FFFFF, 0x00400000,
    0x007FFFFF, 0x00800000, 0x00800001, 0x00FFFFFF, 0x01000000, 0x33800000,
    0x34000000, 0x3EFFFFFF, 0x3F000000, 0x3F7FFFFF, 0x3F800000, 0x3F800001,
    0x3F800002, 0x3FC00000, 0x40000000, 0x40400000, 0x4B000000, 0x4B7FFFFF,
    0x4B800000, 0x4EFFFFFF, 0x4F000000, 0x4F7FFFFF, 0x4F800000, 0x5EFFFFFF,
    0x5F000000, 0x5F7FFFFF, 0x5F800000, 0x7F000000, 0x7F7FFFFE, 0x7F7FFFFF,
    0x7F800000, 0x7F800001, 0x7FC00000, 0x7FFFFFFF
};

static const uint64_t special64[] = {
    0x0000000000000000, 0x0000000000000001, 0x0000000000000002,
    0x0007FFFFFFFFFFFF, 0x000FFFFFFFFFFFFF, 0x0010000000000000,
    0x0010000000000001, 0x001FFFFFFFFFFFFF, 0x3CA0000000000000,
    0x3CB0000000000000, 0x3FDFFFFFFFFFFFFF, 0x3FE0000000000000,
    0x3FEFFFFFFFFFFFFF, 0x3FF0000000000000, 0x3FF0000000000001,
    0x3FF0000000000002, 0x3FF8000000000000, 0x4000000000000000,
    0x4008000000000000, 0x41DFFFFFFFC00000, 0x41E0000000000000,
    0x41EFFFFFFFE00000, 0x41F0000000000000, 0x4330000000000000,
    0x4340000000000000, 0x43DFFFFFFFFFFFFF, 0x43E0000000000000,
    0x43EFFFFFFFFFFFFF, 0x43F0000000000000,
    /* around the binary32 range and its ties */
    0x3690000000000000, 0x3690000000000001, 0x36A0000000000000,
    0x380FFFFFC0000000, 0x380FFFFFE0000000, 0x3810000000000000,
    0x3FF0000010000000, 0x3FF0000030000000, 0x47EFFFFFE0000000,
    0x47EFFFFFEFFFFFFF, 0x47EFFFFFF0000000, 0x47F0000000000000,
    0x7FE0000000000000, 0x7FEFFFFFFFFFFFFF, 0x7FF0000000000000,
    0x7FF0000000000001, 0x7FF8000000000000, 0x7FFFFFFFFFFFFFFF
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define NSPECIAL32 (2 * COUNT(special32))
#define NSPECIAL64 (2 * COUNT(special64))

static inline uint32_t spec32(size_t i)
{
    return special32[i / 2] | ((uint32_t)(i & 1) << 31);
}

static inline uint64_t spec64(size_t i)
{
    return special64[i / 2] | ((uint64_t)(i & 1) << 63);
}

/* A single operand for conversions out of floating point. */
static inline uint64_t fp_one(fmt_t f)
{
    int bias = f.emax / 2;
    switch (rnd() % 5) {
    case 0: return rnd() & (f.frac == 23 ? 0xFFFFFFFFull : ~(uint64_t)0);
    case 1: return mk(f, (int)rnd(), bias + rnd_in(-3, 66), rnd_frac(f));
    case 2: return mk(f, (int)rnd(), bias + (rnd() & 1 ? 31 : 63) - rnd_in(0, 1),
                      rnd_frac(f));
    case 3: return small_int(f);
    default:
        /* the binary32 exponent range seen from binary64 */
        if (f.frac == 52)
            return mk(f, (int)rnd(), bias + (rnd() & 1 ? rnd_in(-155, -120)
                      : rnd_in(124, 130)), rnd() & 1 ? rnd_frac(f)
                      : (rnd_frac(F32) << 29) | ((uint64_t)1 << 28)
                        | (rnd() & 1 ? rnd() & 3 : 0));
        return mk(f, (int)rnd(), rnd_in(0, f.emax), rnd_frac(f));
    }
}

static inline uint64_t int_one(void)
{
    switch (rnd() % 6) {
    case 0: return rnd();
    case 1: return rnd() >> (rnd() % 64);
    case 2: return (uint64_t)(int64_t)rnd_in(-1000, 1000);
    case 3: return (uint64_t)0 - (rnd() >> (rnd() % 64));
    case 4: { /* powers of two and neighbours: rounding boundaries */
        uint64_t v = (uint64_t)1 << (rnd() % 64);
        v += (uint64_t)1 << (rnd() % 64);
        v += (uint64_t)(int64_t)rnd_in(-2, 2);
        return rnd() & 1 ? v : 0 - v;
    }
    default: {
        uint64_t v = ~(uint64_t)0 >> (rnd() % 64);
        v <<= rnd() % 64;
        return v + (uint64_t)(int64_t)rnd_in(-2, 2);
    }
    }
}

static const uint64_t special_int[] = {
    0, 1, 2, 3, 7, 10, 0xFF, 0xFFFF, 0x10000, 0x10001, 0xFFFFFF, 0x1000001,
    0x1000003, 0x7FFFFFFF, 0x80000000, 0x80000001, 0xFFFFFFFF, 0x100000000,
    0x100000001, 0x1FFFFFFFF, 0x7FFFFFFF00000000, 0x80000000FFFFFFFF,
    0x20000000000001, 0x20000000000003, 0x7FFFFFFFFFFFFFFF,
    0x8000000000000000, 0x8000000000000001, 0xFFFFFFFF00000000,
    0xFFFFFFFF00000001, 0xFFFFFFFF7FFFFFFF, 0xFFFFFFFF80000000,
    0xFFFFFFFFFFFFFFFE, 0xFFFFFFFFFFFFFFFF
};

#endif
