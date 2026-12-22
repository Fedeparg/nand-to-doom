/* atan, atan2, asin, acos, all through one kernel:
 * atan t = atan c + atan((t - c)/(1 + t c)) with c = i/32. */
#include "internal.h"
#include "tables.h"

#define ATANPOLY(v) \
    (ATANP0 + (v) * (ATANP1 + (v) * (ATANP2 + (v) * (ATANP3 + (v) * ATANP4))))

/* atan(th + tl), 0 <= th <= 1 */
static dd katan(double th, double tl)
{
    double v, c, z;
    int i;

    if (th < 0.0625) {
        v = th * th;
        return fast_sum(th, th * v * ATANPOLY(v) + tl * (1.0 - v));
    }
    i = (int)(th * 32.0 + 0.5);
    c = (double)i * 0.03125;
    z = ((th - c) + tl) / ((1.0 + th * c) + tl * c);
    v = z * z;
    return fast_sum(atan_tab[i][0], atan_tab[i][1] + (z + z * v * ATANPOLY(v)));
}

/* hi + lo + s * a, |a| <= hi */
static double offset(double hi, double lo, int s, dd a)
{
    dd r = fast_sum(hi, neg_if(s, a.hi));

    return r.hi + (r.lo + (lo + neg_if(s, a.lo)));
}

/* atan2 of double-doubles y, x (finite); the signs are those of the heads */
static double katan2(dd y, dd x)
{
    int ny = is_neg(y.hi), nx = is_neg(x.hi), swap, ev, eu;
    dd u, v, p, a;
    double t, tl, res;

    u.hi = dabs(y.hi);
    u.lo = neg_if(ny, y.lo);
    v.hi = dabs(x.hi);
    v.lo = neg_if(nx, x.lo);
    swap = u.hi > v.hi;
    if (swap) {
        p = u;
        u = v;
        v = p;
    }
    ev = (int)(bits(v.hi) >> 52);
    eu = (int)(bits(u.hi) >> 52);
    if (u.hi == 0.0 || ev - eu > 60) { /* atan t = t to every digit kept */
        if (swap)
            res = PIO2_HI;
        else if (nx)
            res = PI_HI;
        else
            res = u.hi / v.hi;
        return neg_if(ny, res);
    }
    if (ev > 1523 || ev < 523) {
        t = pow2i(ev > 1023 ? -600 : 600);
        u.hi *= t;
        u.lo *= t;
        v.hi *= t;
        v.lo *= t;
    }
    t = u.hi / v.hi;
    p = two_prod(t, v.hi);
    tl = ((((u.hi - p.hi) - p.lo) + u.lo) - t * v.lo) / v.hi;
    a = katan(t, tl);
    if (swap)
        res = offset(PIO2_HI, PIO2_LO, !nx, a);
    else if (nx)
        res = offset(PI_HI, PI_LO, 1, a);
    else
        res = a.hi + a.lo;
    return neg_if(ny, res);
}

double N2D_M(atan)(double x)
{
    u64 a = abits(x);
    double v, t, res;
    dd p, r;

    if (a > INF64)
        return qnan();
    if (a < 0x3E40000000000000ULL) /* 2^-27 */
        return x;
    v = from_bits(a);
    if (a >= 0x4410000000000000ULL) { /* 2^66 */
        res = PIO2_HI;
    } else if (a <= ONE64) {
        r = katan(v, 0.0);
        res = r.hi;
    } else {
        t = 1.0 / v;
        p = two_prod(t, v);
        r = katan(t, ((1.0 - p.hi) - p.lo) / v);
        res = offset(PIO2_HI, PIO2_LO, 1, r);
    }
    return neg_if(is_neg(x), res);
}

double N2D_M(atan2)(double y, double x)
{
    u64 ay = abits(y), ax = abits(x);
    int ny = is_neg(y), nx = is_neg(x);
    dd yy, xx;

    if (ay > INF64 || ax > INF64)
        return qnan();
    if (ax == INF64) {
        if (ay == INF64)
            return neg_if(ny, nx ? PI3O4_HI : PIO4_HI);
        return neg_if(ny, nx ? PI_HI : 0.0);
    }
    if (ay == INF64)
        return neg_if(ny, PIO2_HI);
    if (ay == 0)
        return neg_if(ny, nx ? PI_HI : 0.0);
    if (ax == 0)
        return neg_if(ny, PIO2_HI);
    yy.hi = y;
    yy.lo = 0.0;
    xx.hi = x;
    xx.lo = 0.0;
    return katan2(yy, xx);
}

/* sqrt(1 - x^2) = sqrt((1 - x)(1 + x)) */
static dd cofunction(double x)
{
    return dd_sqrt(dd_mul(two_sum(1.0, -x), two_sum(1.0, x)));
}

double N2D_M(asin)(double x)
{
    u64 a = abits(x);
    dd xx;

    if (a > ONE64) /* out of domain, or NaN */
        return qnan();
    if (a < 0x3E50000000000000ULL) /* 2^-26 */
        return x;
    xx.hi = x;
    xx.lo = 0.0;
    return katan2(xx, cofunction(x));
}

double N2D_M(acos)(double x)
{
    dd xx;

    if (abits(x) > ONE64)
        return qnan();
    xx.hi = x;
    xx.lo = 0.0;
    return katan2(cofunction(x), xx);
}
