/* exp, exp2, expm1.
 * With k the integer nearest to x * 32/ln2 and r = x - k ln2/32 (ln2/32 in
 * two parts), e^x = 2^(k div 32) * 2^((k mod 32)/32) * (1 + r + r^2 P(r)),
 * |r| <= ln2/64; the middle factor comes from a table. */
#include "internal.h"
#include "tables.h"

/* nearest integer, halves away from zero; |t| < 2^30 */
static int nearest(double t)
{
    return (int)(t + (is_neg(t) ? -0.5 : 0.5));
}

#define EXPPOLY(r) \
    (EXPP0 + (r) * (EXPP1 + (r) * (EXPP2 + (r) * (EXPP3 + (r) * EXPP4))))

double N2D_M(__n2d_pack)(double hi, double lo, int n)
{
    dd s = fast_sum(hi, lo);
    u64 u = bits(s.hi), m, q, rest, half;
    int e = (int)(u >> 52) + n, sh;

    if (e >= 0x7FF)
        return inf();
    if (e > 0)
        return from_bits(u + ((u64)(s64)n << 52));
    sh = 1 - e;
    if (sh > 53)
        return 0.0;
    m = (u & FRAC64) | (FRAC64 + 1);
    q = m >> sh;
    rest = m & (((u64)1 << sh) - 1);
    half = (u64)1 << (sh - 1);
    if (rest > half ||
        (rest == half && (s.lo > 0.0 || (s.lo == 0.0 && (q & 1)))))
        q++;
    return from_bits(q);
}

int N2D_M(__n2d_exp)(double x, double xlo, dd *res)
{
    int k = nearest(x * EXP_PER_UNIT), j = k & 31;
    double kd = (double)k, head, tail, r, rlo, q;

    head = x - kd * EXP_STEP_HI; /* exact */
    tail = xlo - kd * EXP_STEP_LO;
    r = head + tail;
    rlo = tail - (r - head);
    /* e^(r + rlo) - 1; rlo times (1 + r) is enough */
    q = r + (rlo + rlo * r + r * r * EXPPOLY(r));
    res->hi = exp2_hi[j];
    res->lo = exp2_lo[j] + exp2_hi[j] * q;
    return (k - j) / 32;
}

double N2D_M(exp)(double x)
{
    u64 a = abits(x);
    dd r;
    int n;

    if (a > INF64)
        return qnan();
    if (x > 710.0)
        return inf();
    if (x < -746.0)
        return 0.0;
    if (a < 0x3C90000000000000ULL) /* 2^-54 */
        return 1.0 + x;
    n = N2D_M(__n2d_exp)(x, 0.0, &r);
    return N2D_M(__n2d_pack)(r.hi, r.lo, n);
}

double N2D_M(exp2)(double x)
{
    u64 a = abits(x);
    double r, z, q;
    int k, j;

    if (a > INF64)
        return qnan();
    if (x >= 1024.0)
        return inf();
    if (x < -1076.0)
        return 0.0;
    if (a < 0x3C90000000000000ULL)
        return 1.0 + x;
    k = nearest(x * 32.0);
    j = k & 31;
    r = x - (double)k * 0.03125; /* exact */
    z = r * LN2_HI;
    q = z + (r * LN2_LO + z * z * EXPPOLY(z));
    return N2D_M(__n2d_pack)(exp2_hi[j], exp2_lo[j] + exp2_hi[j] * q,
                             (k - j) / 32);
}

dd N2D_M(__n2d_expm1)(double x)
{
    dd r, s, p;
    double c, scale;
    int n;

    if (abits(x) < 0x3FD0000000000000ULL) { /* |x| < 0.25 */
        p = two_prod(x, x);
        c = x * p.hi * (EXPM1P0 + x * (EXPM1P1 + x * (EXPM1P2 + x * (EXPM1P3
            + x * (EXPM1P4 + x * (EXPM1P5 + x * (EXPM1P6 + x * (EXPM1P7
            + x * (EXPM1P8 + x * EXPM1P9)))))))));
        r = fast_sum(x, 0.5 * p.hi);
        r.lo += c + 0.5 * p.lo;
        return fast_sum(r.hi, r.lo);
    }
    n = N2D_M(__n2d_exp)(x, 0.0, &r);
    scale = pow2i(n);
    s = two_sum(r.hi * scale, -1.0);
    s.lo += r.lo * scale;
    return two_sum(s.hi, s.lo);
}

double N2D_M(expm1)(double x)
{
    u64 a = abits(x);
    dd r;

    if (a > INF64)
        return qnan();
    if (x > 40.0)
        return N2D_M(exp)(x);
    if (x < -40.0)
        return -1.0;
    if (a < 0x3C90000000000000ULL)
        return x; /* keeps -0 */
    r = N2D_M(__n2d_expm1)(x);
    return r.hi;
}
