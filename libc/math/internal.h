/* Bit patterns and double-double building blocks shared by the library.
 * Self-contained: no libc headers. A "dd" value is the unevaluated sum
 * hi + lo of two doubles. */
#ifndef N2D_MATH_INTERNAL_H
#define N2D_MATH_INTERNAL_H

#include "n2d_math.h"

typedef unsigned int u32;
typedef int s32;
typedef unsigned long long u64;
typedef long long s64;
typedef char n2d_width_check[(sizeof(u32) == 4 && sizeof(u64) == 8) ? 1 : -1];

#define SIGN64 0x8000000000000000ULL
#define INF64 0x7FF0000000000000ULL
#define QNAN64 0x7FF8000000000000ULL
#define FRAC64 0x000FFFFFFFFFFFFFULL
#define ONE64 0x3FF0000000000000ULL
#define SIGN32 0x80000000u
#define INF32 0x7F800000u
#define QNAN32 0x7FC00000u

typedef struct { double hi, lo; } dd;

static inline u64 bits(double x)
{
    union { double f; u64 u; } v;
    v.f = x;
    return v.u;
}

static inline double from_bits(u64 u)
{
    union { double f; u64 u; } v;
    v.u = u;
    return v.f;
}

static inline u32 bitsf(float x)
{
    union { float f; u32 u; } v;
    v.f = x;
    return v.u;
}

static inline float from_bitsf(u32 u)
{
    union { float f; u32 u; } v;
    v.u = u;
    return v.f;
}

static inline double qnan(void) { return from_bits(QNAN64); }
static inline double inf(void) { return from_bits(INF64); }
static inline u64 abits(double x) { return bits(x) & ~SIGN64; }
static inline int is_nan(double x) { return abits(x) > INF64; }
static inline int is_neg(double x) { return (int)(bits(x) >> 63); }
static inline double dabs(double x) { return from_bits(abits(x)); }
static inline double neg_if(int neg, double x)
{
    return from_bits(bits(x) ^ ((u64)neg << 63));
}
/* 2^n for -1022 <= n <= 1023 */
static inline double pow2i(int n) { return from_bits((u64)(u32)(1023 + n) << 52); }

static inline int clz64(u64 x)
{
    int n = 0;
    u32 w = (u32)(x >> 32);

    if (w == 0) {
        n = 32;
        w = (u32)x;
        if (w == 0)
            return 64;
    }
    if (!(w & 0xFFFF0000u)) { n += 16; w <<= 16; }
    if (!(w & 0xFF000000u)) { n += 8; w <<= 8; }
    if (!(w & 0xF0000000u)) { n += 4; w <<= 4; }
    if (!(w & 0xC0000000u)) { n += 2; w <<= 2; }
    if (!(w & 0x80000000u)) n += 1;
    return n;
}

/* Significand (leading one at bit 52) and biased exponent of a finite non-zero
 * magnitude; subnormals are normalised, giving *e <= 0. */
static inline u64 unpack(u64 a, int *e)
{
    u64 m = a & FRAC64;
    int x = (int)(a >> 52) & 0x7FF;

    if (x == 0) {
        int s = clz64(m) - 11;
        m <<= s;
        x = 1 - s;
    } else {
        m |= FRAC64 + 1;
    }
    *e = x;
    return m;
}

/* exact sum, any magnitudes */
static inline dd two_sum(double a, double b)
{
    dd r;
    double t;

    r.hi = a + b;
    t = r.hi - a;
    r.lo = (a - (r.hi - t)) + (b - t);
    return r;
}

/* exact sum if |a| >= |b| or a == 0 */
static inline dd fast_sum(double a, double b)
{
    dd r;

    r.hi = a + b;
    r.lo = b - (r.hi - a);
    return r;
}

/* a rounded to 26 significant bits; a - hi26(a) then has at most 26 too */
static inline double hi26(double a)
{
    return from_bits((bits(a) + 0x4000000ULL) & ~0x7FFFFFFULL);
}

/* exact product (no overflow, error term not below the subnormal range) */
static inline dd two_prod(double a, double b)
{
    dd r;
    double ah = hi26(a), al = a - ah, bh = hi26(b), bl = b - bh;

    r.hi = a * b;
    r.lo = ((ah * bh - r.hi) + ah * bl + al * bh) + al * bl;
    return r;
}

static inline dd dd_mul(dd a, dd b)
{
    dd p = two_prod(a.hi, b.hi);

    p.lo += a.hi * b.lo + a.lo * b.hi;
    return fast_sum(p.hi, p.lo);
}

static inline dd dd_div(dd a, dd b)
{
    double q = a.hi / b.hi;
    dd p = two_prod(q, b.hi);
    double c = ((((a.hi - p.hi) - p.lo) + a.lo) - q * b.lo) / b.hi;

    return fast_sum(q, c);
}

static inline dd dd_sqrt(dd a)
{
    double s, c;
    dd p;

    if (a.hi == 0.0) {
        p.hi = a.hi;
        p.lo = 0.0;
        return p;
    }
    s = N2D_M(sqrt)(a.hi);
    p = two_prod(s, s);
    c = (((a.hi - p.hi) - p.lo) + a.lo) / (s + s);
    return fast_sum(s, c);
}

/* (hi + lo) * 2^n rounded once; hi + lo positive, normal and |lo| small
 * against hi. Overflows to infinity, rounds into the subnormals. */
double N2D_M(__n2d_pack)(double hi, double lo, int n);
/* exp(x + xlo) = (hi + lo) * 2^n for |x| < 1100; returns n */
int N2D_M(__n2d_exp)(double x, double xlo, dd *r);
/* e^x - 1 as a normalised dd, for |x| <= 50 */
dd N2D_M(__n2d_expm1)(double x);
/* log of a finite positive x, relative error below 2^-65 */
dd N2D_M(__n2d_log)(double x);
/* log(1 + xh + xl) for finite xh > -1 */
dd N2D_M(__n2d_log1p)(double xh, double xl);

#endif
