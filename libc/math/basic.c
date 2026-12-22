/* Sign, rounding to integers, exponent manipulation, neighbours, min/max and
 * classification: all on the bit pattern, exact. */
#include "internal.h"

#define LONG_TOP ((s64)((unsigned long)-1 >> 1))
#define LLONG_TOP ((s64)(~(u64)0 >> 1))

int N2D_M(__fpclassify)(double x)
{
    u64 a = abits(x);

    if (a > INF64)
        return FP_NAN;
    if (a == INF64)
        return FP_INFINITE;
    if (a == 0)
        return FP_ZERO;
    return a <= FRAC64 ? FP_SUBNORMAL : FP_NORMAL;
}

int N2D_M(__signbit)(double x) { return is_neg(x); }
int N2D_M(__isnan)(double x) { return is_nan(x); }
int N2D_M(__isinf)(double x) { return abits(x) == INF64; }
int N2D_M(__isfinite)(double x) { return abits(x) < INF64; }

double N2D_M(fabs)(double x) { return dabs(x); }

double N2D_M(copysign)(double x, double y)
{
    return from_bits(abits(x) | (bits(y) & SIGN64));
}

double N2D_M(nan)(const char *tag)
{
    (void)tag;
    return qnan();
}

double N2D_M(trunc)(double x)
{
    u64 u = bits(x);
    int e = (int)((u >> 52) & 0x7FF) - 1023;

    if (e < 0)
        return from_bits(u & SIGN64);
    if (e >= 52)
        return x;
    return from_bits(u & ~(FRAC64 >> e));
}

/* towards -inf if down, towards +inf otherwise */
static double directed(double x, int down)
{
    u64 u = bits(x), mask;
    int e = (int)((u >> 52) & 0x7FF) - 1023;
    int away = (int)(u >> 63) == down;

    if (e >= 52)
        return x;
    if (e < 0) {
        if (!away || (u & ~SIGN64) == 0)
            return from_bits(u & SIGN64);
        return from_bits((u & SIGN64) | ONE64);
    }
    mask = FRAC64 >> e;
    if ((u & mask) == 0)
        return x;
    if (away)
        u += mask + 1; /* a carry into the exponent is what is wanted */
    return from_bits(u & ~mask);
}

double N2D_M(floor)(double x) { return directed(x, 1); }
double N2D_M(ceil)(double x) { return directed(x, 0); }

double N2D_M(round)(double x)
{
    u64 u = bits(x), mask;
    int e = (int)((u >> 52) & 0x7FF) - 1023;

    if (e >= 52)
        return x;
    if (e < 0)
        return from_bits((u & SIGN64) | (e == -1 ? ONE64 : 0));
    mask = FRAC64 >> e;
    u += (mask >> 1) + 1;
    return from_bits(u & ~mask);
}

double N2D_M(rint)(double x)
{
    u64 u = bits(x), mask, half, rest;
    int e = (int)((u >> 52) & 0x7FF) - 1023;

    if (e >= 52)
        return x;
    if (e < 0) {
        if (e == -1 && (u & FRAC64) != 0)
            return from_bits((u & SIGN64) | ONE64);
        return from_bits(u & SIGN64);
    }
    mask = FRAC64 >> e;
    half = (mask >> 1) + 1;
    rest = u & mask;
    u &= ~mask;
    if (rest > half || (rest == half && (u & (mask + 1))))
        u += mask + 1;
    return from_bits(u);
}

double N2D_M(nearbyint)(double x) { return N2D_M(rint)(x); }

/* an integral double as an integer in [-top - 1, top]; saturates, NaN gives top */
static s64 to_int(double x, s64 top)
{
    u64 u = bits(x), a = u & ~SIGN64, m;
    int neg = (int)(u >> 63);
    int e = (int)(a >> 52) - 1023;

    if (a > INF64)
        return top;
    if (e < 0)
        return 0;
    if (e >= 63)
        return neg ? -top - 1 : top;
    m = (a & FRAC64) | (FRAC64 + 1);
    m = e >= 52 ? m << (e - 52) : m >> (52 - e);
    if (m > (u64)top)
        return neg ? -top - 1 : top;
    return neg ? -(s64)m : (s64)m;
}

long N2D_M(lround)(double x) { return (long)to_int(N2D_M(round)(x), LONG_TOP); }
long N2D_M(lrint)(double x) { return (long)to_int(N2D_M(rint)(x), LONG_TOP); }
long long N2D_M(llround)(double x) { return to_int(N2D_M(round)(x), LLONG_TOP); }
long long N2D_M(llrint)(double x) { return to_int(N2D_M(rint)(x), LLONG_TOP); }

double N2D_M(modf)(double x, double *ip)
{
    u64 sign = bits(x) & SIGN64;
    double i;

    if (is_nan(x)) {
        *ip = x;
        return x;
    }
    i = N2D_M(trunc)(x);
    *ip = i;
    if (abits(x) == INF64)
        return from_bits(sign);
    return from_bits(abits(x - i) | sign);
}

double N2D_M(frexp)(double x, int *e)
{
    u64 a = abits(x), m;
    int ex;

    *e = 0;
    if (a == 0 || a >= INF64)
        return x;
    m = unpack(a, &ex);
    *e = ex - 1022;
    return from_bits((bits(x) & SIGN64) | 0x3FE0000000000000ULL | (m & FRAC64));
}

double N2D_M(scalbn)(double x, int n)
{
    u64 a = abits(x), sign = bits(x) & SIGN64, m, q, rest, half;
    int e, s;

    if (a == 0 || a >= INF64)
        return x;
    m = unpack(a, &e);
    if (n > 5000)
        n = 5000;
    if (n < -5000)
        n = -5000;
    e += n;
    if (e >= 0x7FF)
        return from_bits(sign | INF64);
    if (e > 0)
        return from_bits(sign | ((u64)(u32)e << 52) | (m & FRAC64));
    s = 1 - e;
    if (s > 53)
        return from_bits(sign);
    q = m >> s;
    rest = m & (((u64)1 << s) - 1);
    half = (u64)1 << (s - 1);
    if (rest > half || (rest == half && (q & 1)))
        q++;
    return from_bits(sign | q);
}

double N2D_M(ldexp)(double x, int n) { return N2D_M(scalbn)(x, n); }

double N2D_M(scalbln)(double x, long n)
{
    return N2D_M(scalbn)(x, n > 5000 ? 5000 : n < -5000 ? -5000 : (int)n);
}

int N2D_M(ilogb)(double x)
{
    u64 a = abits(x);
    int e;

    if (a == 0)
        return FP_ILOGB0;
    if (a >= INF64)
        return FP_ILOGBNAN;
    (void)unpack(a, &e);
    return e - 1023;
}

double N2D_M(logb)(double x)
{
    u64 a = abits(x);

    if (a == 0)
        return -inf();
    if (a >= INF64)
        return from_bits(a);
    return (double)N2D_M(ilogb)(x);
}

double N2D_M(nextafter)(double x, double y)
{
    u64 u = bits(x);

    if (is_nan(x) || is_nan(y))
        return qnan();
    if (x == y)
        return y;
    if ((u & ~SIGN64) == 0)
        return from_bits((bits(y) & SIGN64) | 1);
    if ((x < y) == (x > 0.0))
        u++;
    else
        u--;
    return from_bits(u);
}

/* -0 orders below +0 here; C leaves that case open */
static int below(double x, double y)
{
    if (x == y)
        return is_neg(x) && !is_neg(y);
    return x < y;
}

double N2D_M(fmin)(double x, double y)
{
    if (is_nan(x))
        return y;
    if (is_nan(y))
        return x;
    return below(y, x) ? y : x;
}

double N2D_M(fmax)(double x, double y)
{
    if (is_nan(x))
        return y;
    if (is_nan(y))
        return x;
    return below(x, y) ? y : x;
}

double N2D_M(fdim)(double x, double y)
{
    if (is_nan(x) || is_nan(y))
        return qnan();
    return x > y ? x - y : 0.0;
}
