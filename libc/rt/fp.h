/* IEEE-754 binary32/binary64 building blocks shared by the soft-float files.
 * Rounding is to nearest, ties to even; NaN results are the canonical quiet NaN
 * (the one RV32F/D would produce); no exception flags.
 *
 * Working form of a finite value: sign, biased exponent e and significand sig
 * with the leading one at bit 30 (binary32) or 62 (binary64), standing for
 * sig * 2^(e - bias - 30 or 62). The bits below the fraction are guard bits;
 * the lowest one is "sticky" (OR of everything shifted out). */
#ifndef N2D_RT_FP_H
#define N2D_RT_FP_H

#include "rt.h"

#define F32_SIGN 0x80000000u
#define F32_INF  0x7F800000u
#define F32_QNAN 0x7FC00000u
#define F64_SIGN 0x8000000000000000ull
#define F64_INF  0x7FF0000000000000ull
#define F64_QNAN 0x7FF8000000000000ull
#define F64_FRAC 0x000FFFFFFFFFFFFFull

typedef union { float f; u32 u; } rt_f32;
typedef union { double f; u64 u; } rt_f64;

static inline u32 bits32(float f) { rt_f32 v; v.f = f; return v.u; }
static inline float from32(u32 u) { rt_f32 v; v.u = u; return v.f; }
static inline u64 bits64(double f) { rt_f64 v; v.f = f; return v.u; }
static inline double from64(u64 u) { rt_f64 v; v.u = u; return v.f; }

static inline int clz64(u64 x)
{
    rt_dw d;
    d.w = x;
    return d.s.hi ? rt_clz32(d.s.hi) : 32 + rt_clz32(d.s.lo);
}

/* Right shift that keeps the lost bits in bit 0. n >= 0. */
static inline u32 shr_sticky32(u32 x, int n)
{
    if (n == 0)
        return x;
    if (n >= 32)
        return x != 0;
    return (x >> n) | ((x << (32 - n)) != 0);
}

static inline u64 shr_sticky64(u64 x, int n)
{
    if (n == 0)
        return x;
    if (n >= 64)
        return x != 0;
    return (x >> n) | ((x << (64 - n)) != 0);
}

/* Round and encode. sig < 2^31; it is normalised unless e <= 1. The leading one
 * is added into the exponent field, so a carry out of the fraction (to the next
 * binade, to the smallest normal or to infinity) needs no special case. */
static inline u32 pack32(u32 sign, int e, u32 sig)
{
    u32 rest, base;

    if (e >= 0xFF)
        return sign | F32_INF;
    if (e <= 0) {
        sig = shr_sticky32(sig, 1 - e);
        base = 0;
    } else {
        base = (u32)(e - 1) << 23;
    }
    rest = sig & 0x7Fu;
    sig = (sig + 0x40u) >> 7;
    if (rest == 0x40u)
        sig &= ~1u;
    return sign | (base + sig);
}

static inline u64 pack64(u64 sign, int e, u64 sig)
{
    u32 rest;
    u64 base;

    if (e >= 0x7FF)
        return sign | F64_INF;
    if (e <= 0) {
        sig = shr_sticky64(sig, 1 - e);
        base = 0;
    } else {
        base = (u64)(u32)(e - 1) << 52;
    }
    rest = (u32)sig & 0x3FFu;
    sig = (sig + 0x200u) >> 10;
    if (rest == 0x200u)
        sig &= ~(u64)1;
    return sign | (base + sig);
}

/* Significand (leading one at bit 23 / 52) and exponent of a finite non-zero
 * value; subnormals are normalised, giving e <= 0. */
static inline u32 unpack32(u32 x, int *e)
{
    u32 m = x & 0x007FFFFFu;
    int exp = (int)((x >> 23) & 0xFFu);

    if (exp == 0) {
        int s = rt_clz32(m) - 8;
        m <<= s;
        exp = 1 - s;
    } else {
        m |= 0x00800000u;
    }
    *e = exp;
    return m;
}

static inline u64 unpack64(u64 x, int *e)
{
    u64 m = x & F64_FRAC;
    int exp = (int)((x >> 52) & 0x7FFu);

    if (exp == 0) {
        int s = clz64(m) - 11;
        m <<= s;
        exp = 1 - s;
    } else {
        m |= F64_FRAC + 1;
    }
    *e = exp;
    return m;
}

#endif
