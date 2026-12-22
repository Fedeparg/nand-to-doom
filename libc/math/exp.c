/* exp, exp2, expm1.
 * x = k ln2/64 + r, |r| <= ln2/128: e^x = 2^(k/64) (1 + r + r^2 P(r)). */
#include "internal.h"
#include "tables.h"

#define SHIFT 0x1.8p52 /* adding it leaves the nearest integer in the low bits */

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
    double t, kd, a, b, r, rt, q;
    int k, j;

    t = x * EXP_INVSTEP + SHIFT;
    k = (int)(u32)bits(t);
    kd = t - SHIFT;
    a = x - kd * EXP_STEP_HI; /* exact */
    b = kd * EXP_STEP_LO - xlo;
    r = a - b;
    rt = (a - r) - b;
    q = r + (rt + rt * r
             + r * r * (EXPP0 + r * (EXPP1 + r * (EXPP2 + r * EXPP3))));
    j = k & 63;
    res->hi = exp_tab[j][0];
    res->lo = exp_tab[j][1] + exp_tab[j][0] * q;
    return (k - j) / 64;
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
    double t, kd, r, z, q;
    int k, j;

    if (a > INF64)
        return qnan();
    if (x >= 1024.0)
        return inf();
    if (x < -1076.0)
        return 0.0;
    if (a < 0x3C90000000000000ULL)
        return 1.0 + x;
    t = x * 64.0 + SHIFT;
    k = (int)(u32)bits(t);
    kd = t - SHIFT;
    r = x - kd * 0.015625; /* exact */
    z = r * LN2_HI;
    q = z + (r * LN2_LO
             + z * z * (EXPP0 + z * (EXPP1 + z * (EXPP2 + z * EXPP3))));
    j = k & 63;
    return N2D_M(__n2d_pack)(exp_tab[j][0], exp_tab[j][1] + exp_tab[j][0] * q,
                             (k - j) / 64);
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
