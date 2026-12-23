/* sinh, cosh, tanh and their inverses, on the exp and log kernels. */
#include "internal.h"
#include "tables.h"

/* e^x as a normalised double-double, 0 <= x < 40 */
static dd exp_dd(double x)
{
    dd r;
    double s = pow2i(N2D_M(__n2d_exp)(x, 0.0, &r));

    return fast_sum(r.hi * s, r.lo * s);
}

/* e^x / 2 for large x */
static double half_exp(double x)
{
    dd r;
    int n = N2D_M(__n2d_exp)(x, 0.0, &r);

    return N2D_M(__n2d_pack)(r.hi, r.lo, n - 1);
}

double N2D_M(sinh)(double x)
{
    u64 a = abits(x);
    double v, z, res;
    dd e;

    if (a > INF64)
        return qnan();
    if (a == INF64 || a < 0x3E40000000000000ULL) /* 2^-27 */
        return x;
    v = from_bits(a);
    if (v < 1.0) {
        z = v * v;
        res = v + v * z * (SINHP0 + z * (SINHP1 + z * (SINHP2 + z * (SINHP3
              + z * (SINHP4 + z * (SINHP5 + z * SINHP6))))));
    } else if (v < 22.0) {
        e = exp_dd(v);
        res = 0.5 * (e.hi + (e.lo - 1.0 / e.hi));
    } else {
        res = v > 711.0 ? inf() : half_exp(v);
    }
    return neg_if(is_neg(x), res);
}

double N2D_M(cosh)(double x)
{
    u64 a = abits(x);
    double v;
    dd e;

    if (a > INF64)
        return qnan();
    v = from_bits(a);
    if (a < 0x3E40000000000000ULL)
        return 1.0;
    if (v < 22.0) {
        e = exp_dd(v);
        return 0.5 * (e.hi + (e.lo + 1.0 / e.hi));
    }
    return v > 711.0 ? inf() : half_exp(v);
}

double N2D_M(tanh)(double x)
{
    u64 a = abits(x);
    double v;
    dd e, d, q;

    if (a > INF64)
        return qnan();
    if (a < 0x3E40000000000000ULL)
        return x;
    v = from_bits(a);
    if (v > 22.0)
        return neg_if(is_neg(x), 1.0);
    e = N2D_M(__n2d_expm1)(v + v);
    d = two_sum(2.0, e.hi);
    d.lo += e.lo;
    q = dd_div(e, d);
    return neg_if(is_neg(x), q.hi);
}

/* log(2 v), v huge */
static double log_twice(double v)
{
    dd l = N2D_M(__n2d_log)(v), s = two_sum(l.hi, LN2_HI);

    return s.hi + (s.lo + l.lo + LN2_LO);
}

double N2D_M(asinh)(double x)
{
    u64 a = abits(x);
    double v;
    dd p, s, d, q, t, l;

    if (a > INF64)
        return qnan();
    if (a == INF64 || a < 0x3E40000000000000ULL)
        return x;
    v = from_bits(a);
    if (v > 0x1p28) {
        l.hi = log_twice(v);
    } else {
        /* log1p(v + v^2 / (1 + sqrt(1 + v^2))) */
        p = two_prod(v, v);
        s = two_sum(1.0, p.hi);
        s.lo += p.lo;
        s = dd_sqrt(s);
        d = two_sum(1.0, s.hi);
        d.lo += s.lo;
        q = dd_div(p, d);
        t = two_sum(v, q.hi);
        l = N2D_M(__n2d_log1p)(t.hi, t.lo + q.lo);
    }
    return neg_if(is_neg(x), l.hi);
}

double N2D_M(acosh)(double x)
{
    double t;
    dd s, u, r, tt;

    if (is_nan(x) || x < 1.0)
        return qnan();
    if (abits(x) == INF64)
        return x;
    if (x > 0x1p28)
        return log_twice(x);
    /* log1p(t + sqrt(t (x + 1))), t = x - 1 exact */
    t = x - 1.0;
    tt.hi = t;
    tt.lo = 0.0;
    s = dd_sqrt(dd_mul(tt, two_sum(x, 1.0)));
    u = two_sum(t, s.hi);
    r = N2D_M(__n2d_log1p)(u.hi, u.lo + s.lo);
    return r.hi;
}

double N2D_M(atanh)(double x)
{
    u64 a = abits(x);
    double v;
    dd n, q, l;

    if (a > ONE64)
        return qnan();
    if (a == ONE64)
        return neg_if(is_neg(x), inf());
    if (a < 0x3E40000000000000ULL)
        return x;
    v = from_bits(a);
    n.hi = v + v;
    n.lo = 0.0;
    q = dd_div(n, two_sum(1.0, -v));
    l = N2D_M(__n2d_log1p)(q.hi, q.lo);
    return neg_if(is_neg(x), 0.5 * l.hi);
}
