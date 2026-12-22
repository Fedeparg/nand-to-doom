/* The float variants. Exact ones work on the bit pattern; the rest compute in
 * double and round once more (error stays within 0.5 + 2^-28 float ulp). */
#include "internal.h"

int N2D_M(__fpclassifyf)(float x)
{
    u32 a = bitsf(x) & ~SIGN32;

    if (a > INF32)
        return FP_NAN;
    if (a == INF32)
        return FP_INFINITE;
    if (a == 0)
        return FP_ZERO;
    return a < 0x00800000u ? FP_SUBNORMAL : FP_NORMAL;
}

int N2D_M(__signbitf)(float x) { return (int)(bitsf(x) >> 31); }
int N2D_M(__isnanf)(float x) { return (bitsf(x) & ~SIGN32) > INF32; }
int N2D_M(__isinff)(float x) { return (bitsf(x) & ~SIGN32) == INF32; }
int N2D_M(__isfinitef)(float x) { return (bitsf(x) & ~SIGN32) < INF32; }

float N2D_M(fabsf)(float x) { return from_bitsf(bitsf(x) & ~SIGN32); }

float N2D_M(copysignf)(float x, float y)
{
    return from_bitsf((bitsf(x) & ~SIGN32) | (bitsf(y) & SIGN32));
}

float N2D_M(truncf)(float x)
{
    u32 u = bitsf(x);
    int e = (int)((u >> 23) & 0xFF) - 127;

    if (e < 0)
        return from_bitsf(u & SIGN32);
    if (e >= 23)
        return x;
    return from_bitsf(u & ~(0x007FFFFFu >> e));
}

static float directedf(float x, int down)
{
    u32 u = bitsf(x), mask;
    int e = (int)((u >> 23) & 0xFF) - 127;
    int away = (int)(u >> 31) == down;

    if (e >= 23)
        return x;
    if (e < 0) {
        if (!away || (u & ~SIGN32) == 0)
            return from_bitsf(u & SIGN32);
        return from_bitsf((u & SIGN32) | 0x3F800000u);
    }
    mask = 0x007FFFFFu >> e;
    if ((u & mask) == 0)
        return x;
    if (away)
        u += mask + 1;
    return from_bitsf(u & ~mask);
}

float N2D_M(floorf)(float x) { return directedf(x, 1); }
float N2D_M(ceilf)(float x) { return directedf(x, 0); }

float N2D_M(roundf)(float x)
{
    u32 u = bitsf(x), mask;
    int e = (int)((u >> 23) & 0xFF) - 127;

    if (e >= 23)
        return x;
    if (e < 0)
        return from_bitsf((u & SIGN32) | (e == -1 ? 0x3F800000u : 0));
    mask = 0x007FFFFFu >> e;
    u += (mask >> 1) + 1;
    return from_bitsf(u & ~mask);
}

float N2D_M(rintf)(float x)
{
    u32 u = bitsf(x), mask, half, rest;
    int e = (int)((u >> 23) & 0xFF) - 127;

    if (e >= 23)
        return x;
    if (e < 0) {
        if (e == -1 && (u & 0x007FFFFFu) != 0)
            return from_bitsf((u & SIGN32) | 0x3F800000u);
        return from_bitsf(u & SIGN32);
    }
    mask = 0x007FFFFFu >> e;
    half = (mask >> 1) + 1;
    rest = u & mask;
    u &= ~mask;
    if (rest > half || (rest == half && (u & (mask + 1))))
        u += mask + 1;
    return from_bitsf(u);
}

float N2D_M(nearbyintf)(float x) { return N2D_M(rintf)(x); }

float N2D_M(nextafterf)(float x, float y)
{
    u32 u = bitsf(x);

    if (N2D_M(__isnanf)(x) || N2D_M(__isnanf)(y))
        return from_bitsf(QNAN32);
    if (x == y)
        return y;
    if ((u & ~SIGN32) == 0)
        return from_bitsf((bitsf(y) & SIGN32) | 1);
    if ((x < y) == (x > 0.0F))
        u++;
    else
        u--;
    return from_bitsf(u);
}

float N2D_M(nanf)(const char *tag)
{
    (void)tag;
    return from_bitsf(QNAN32);
}

#define D(x) ((double)(x))
#define F1(name) \
    float N2D_M(name##f)(float x) { return (float)N2D_M(name)(D(x)); }
#define F2(name) \
    float N2D_M(name##f)(float x, float y) \
    { return (float)N2D_M(name)(D(x), D(y)); }

F2(fmin) F2(fmax) F2(fdim) F2(fmod) F2(remainder) F2(hypot) F2(pow) F2(atan2)
F1(logb) F1(cbrt) F1(exp) F1(exp2) F1(expm1) F1(log) F1(log2) F1(log10)
F1(log1p) F1(sin) F1(cos) F1(tan) F1(asin) F1(acos) F1(atan) F1(sinh) F1(cosh)
F1(tanh) F1(asinh) F1(acosh) F1(atanh)

long N2D_M(lroundf)(float x) { return N2D_M(lround)(D(x)); }
long N2D_M(lrintf)(float x) { return N2D_M(lrint)(D(x)); }
long long N2D_M(llroundf)(float x) { return N2D_M(llround)(D(x)); }
long long N2D_M(llrintf)(float x) { return N2D_M(llrint)(D(x)); }
int N2D_M(ilogbf)(float x) { return N2D_M(ilogb)(D(x)); }

float N2D_M(remquof)(float x, float y, int *q)
{
    return (float)N2D_M(remquo)(D(x), D(y), q);
}

float N2D_M(modff)(float x, float *ip)
{
    double i, f = N2D_M(modf)(D(x), &i);

    *ip = (float)i;
    return (float)f;
}

float N2D_M(frexpf)(float x, int *e)
{
    return (float)N2D_M(frexp)(D(x), e);
}

float N2D_M(scalbnf)(float x, int n) { return (float)N2D_M(scalbn)(D(x), n); }
float N2D_M(ldexpf)(float x, int n) { return (float)N2D_M(scalbn)(D(x), n); }
float N2D_M(scalblnf)(float x, long n) { return (float)N2D_M(scalbln)(D(x), n); }
