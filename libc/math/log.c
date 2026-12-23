/* log, log2, log10, log1p, pow.
 * x = 2^k m with m in [sqrt(1/2), sqrt(2)]. c = j/128 is the grid point nearest
 * to m and inv a short (10-bit) value close to 1/c, both from the table index
 * j; then log x = k ln2 - log(inv) + log(1 + r) with r = m inv - 1, which is
 * formed without rounding error, and log(1 + r) = r - r^2/2 + r^3 Q(r). */
#include "internal.h"
#include "tables.h"

/* fraction bits of sqrt(2) */
#define SQRT2_FRAC 0x6A09E667F3BCDULL

struct red {
    int k, t; /* exponent, table position j - LOG_FIRST */
    double r, rt; /* r + rt = m inv - 1 exactly */
};

/* x finite and positive */
static struct red reduce(double x)
{
    u64 frac;
    double m, upper, g;
    struct red d;
    dd s;
    int e, shift, j;

    frac = unpack(bits(x), &e) & FRAC64; /* x = 1.frac * 2^(e - 1023) */
    shift = frac > SQRT2_FRAC;           /* then m is 1.frac / 2 */
    d.k = e - 1023 + shift;
    m = from_bits(((u64)(u32)(1023 - shift) << 52) | frac);
    /* j = round(128 m), from the leading bits of 1.frac */
    j = (int)(((frac | (FRAC64 + 1)) + ((u64)1 << (44 + shift))) >> (45 + shift));
    d.t = j - LOG_FIRST;
    g = log_inv[d.t];
    /* 32 upper bits of m times 10 bits of g, and the rest times g: exact */
    upper = from_bits(bits(m) & ~0x1FFFFFULL);
    s = two_sum(upper * g - 1.0, (m - upper) * g);
    d.r = s.hi;
    d.rt = s.lo;
    return d;
}

#define LOGPOLY(r) \
    (LOGP0 + (r) * (LOGP1 + (r) * (LOGP2 + (r) * (LOGP3 \
     + (r) * (LOGP4 + (r) * (LOGP5 + (r) * LOGP6))))))

/* k ln2 + log m, to double-double accuracy; k == 0 gives log m alone */
static dd log_parts(const struct red *d, double kd)
{
    double r = d->r, lo;
    dd a, b, c, p;

    a = two_sum(kd * LN2_TRIM_HI, log_c_hi[d->t]); /* product exact */
    b = two_sum(a.hi, r);
    p = two_prod(r, r);
    c = two_sum(b.hi, -0.5 * p.hi);
    lo = a.lo + b.lo + c.lo + d->rt * (1.0 - r) - 0.5 * p.lo
         + r * p.hi * LOGPOLY(r)
         + kd * LN2_TRIM_LO + log_c_lo[d->t];
    return fast_sum(c.hi, lo);
}

dd N2D_M(__n2d_log)(double x)
{
    struct red d = reduce(x);

    return log_parts(&d, (double)d.k);
}

dd N2D_M(__n2d_log1p)(double xh, double xl)
{
    dd u = two_sum(1.0, xh), r;

    r = N2D_M(__n2d_log)(u.hi);
    r.lo += (u.lo + xl) / u.hi;
    return fast_sum(r.hi, r.lo);
}

/* the result for x <= 0, infinity or NaN; x is not a finite positive number */
static double log_special(double x)
{
    if (abits(x) == 0)
        return -inf();
    if (bits(x) == INF64)
        return x;
    return qnan();
}

#define LOG_SPECIAL(x) (bits(x) == 0 || bits(x) >= INF64)

double N2D_M(log)(double x)
{
    struct red d;
    double r, kd, lo;
    dd a, b;

    if (LOG_SPECIAL(x))
        return log_special(x);
    d = reduce(x);
    r = d.r;
    kd = (double)d.k;
    a = fast_sum(kd * LN2_TRIM_HI, log_c_hi[d.t]);
    b = fast_sum(a.hi, r);
    lo = a.lo + b.lo + d.rt * (1.0 - r) + kd * LN2_TRIM_LO
         + log_c_lo[d.t] + r * r * (-0.5 + r * LOGPOLY(r));
    return b.hi + lo;
}

double N2D_M(log2)(double x)
{
    struct red d;
    dd v, c, s;

    if (LOG_SPECIAL(x))
        return log_special(x);
    d = reduce(x);
    v = log_parts(&d, 0.0);
    c.hi = IVLN2_HI;
    c.lo = IVLN2_LO;
    v = dd_mul(v, c);
    s = two_sum((double)d.k, v.hi); /* exact when x is a power of two */
    return s.hi + (s.lo + v.lo);
}

double N2D_M(log10)(double x)
{
    struct red d;
    dd v, c, s, p;
    double kd;

    if (LOG_SPECIAL(x))
        return log_special(x);
    d = reduce(x);
    v = log_parts(&d, 0.0);
    c.hi = IVLN10_HI;
    c.lo = IVLN10_LO;
    v = dd_mul(v, c);
    kd = (double)d.k;
    p = two_prod(kd, LOG10_2_HI);
    s = two_sum(p.hi, v.hi);
    return s.hi + (s.lo + v.lo + p.lo + kd * LOG10_2_LO);
}

double N2D_M(log1p)(double x)
{
    u64 a = abits(x);
    dd r;

    if (a > INF64)
        return qnan();
    if (x == -1.0)
        return -inf();
    if (x < -1.0)
        return qnan();
    if (a == INF64 || a < 0x3C90000000000000ULL)
        return x;
    r = N2D_M(__n2d_log1p)(x, 0.0);
    return r.hi;
}

/* 0: not an integer, 1: odd integer, 2: even integer (y finite, non-zero) */
static int int_kind(double y)
{
    u64 a = abits(y);
    int e = (int)(a >> 52) - 1023;

    if (e < 0)
        return 0;
    if (e > 52)
        return 2;
    if (a & (FRAC64 >> e))
        return 0;
    if (e == 0)
        return 1;
    return (a >> (52 - e)) & 1 ? 1 : 2;
}

double N2D_M(pow)(double x, double y)
{
    u64 ax = abits(x), ay = abits(y);
    int kind, neg = 0, n;
    double e;
    dd l, p, r;

    if (ay == 0 || bits(x) == ONE64)
        return 1.0;
    if (ax > INF64 || ay > INF64)
        return qnan();
    if (ay == INF64) {
        if (ax == ONE64)
            return 1.0;
        return (ax > ONE64) == !is_neg(y) ? inf() : 0.0;
    }
    kind = int_kind(y);
    if (ax == 0 || ax == INF64) {
        /* zero to a negative power and infinity to a positive one blow up */
        double v = (ax == 0) == is_neg(y) ? inf() : 0.0;
        return neg_if(kind == 1 && is_neg(x), v);
    }
    if (is_neg(x)) {
        if (kind == 0)
            return qnan();
        neg = kind == 1;
        x = from_bits(ax);
    }
    if (ax == ONE64)
        return neg ? -1.0 : 1.0;
    if (bits(y) == 0x4000000000000000ULL) /* y == 2 */
        return x * x;
    if (bits(y) == 0x3FE0000000000000ULL) /* y == 0.5, x > 0 here */
        return N2D_M(sqrt)(x);
    if (ay > 0x43F0000000000000ULL) /* |y| > 2^64: certain over/underflow */
        return (ax > ONE64) == !is_neg(y) ? inf() : 0.0;
    if (ay < 0x3BE0000000000000ULL) /* |y| < 2^-65 */
        return neg ? -1.0 : 1.0;
    l = N2D_M(__n2d_log)(x);
    e = y * l.hi;
    if (e > 710.0)
        return neg_if(neg, inf());
    if (e < -746.0)
        return neg_if(neg, 0.0);
    p = two_prod(y, l.hi);
    n = N2D_M(__n2d_exp)(p.hi, p.lo + y * l.lo, &r);
    return neg_if(neg, N2D_M(__n2d_pack)(r.hi, r.lo, n));
}
