/* fmod, remainder, remquo: exact, by integer long division of significands. */
#include "internal.h"

/* m * 2^(e - 1075) with m < 2^54, known to be representable */
static double pack_exact(u64 sign, u64 m, int e)
{
    if (m == 0)
        return from_bits(sign);
    while (m <= FRAC64 && e > 1) {
        m <<= 1;
        e--;
    }
    if (e < 1) {
        m >>= 1 - e;
        e = 1;
    }
    if (m <= FRAC64)
        return from_bits(sign | m);
    return from_bits(sign | (((u64)(u32)(e - 1) << 52) + m));
}

/* kind 0: truncated quotient (fmod); 1: quotient rounded to nearest even */
static double reduce(double x, double y, int kind, u32 *quo)
{
    u64 ax = abits(x), ay = abits(y), sign = bits(x) & SIGN64;
    u64 r, my, t, d;
    int ex, ey, n, s;
    u32 q = 0;

    *quo = 0;
    if (ax > INF64 || ay > INF64 || ax == INF64 || ay == 0)
        return qnan();
    if (ay == INF64 || ax == 0)
        return x;
    r = unpack(ax, &ex);
    my = unpack(ay, &ey);
    if (ax >= ay) {
        n = ex - ey;
        if (r >= my) {
            r -= my;
            q = 1;
        }
        while (n > 0) { /* r < my < 2^53, so r << 11 fits */
            s = n > 11 ? 11 : n;
            t = r << s;
            d = t / my;
            r = t - d * my;
            q = (q << s) + (u32)d;
            n -= s;
        }
        ex = ey;
    }
    if (kind) {
        if (ex == ey && (2 * r > my || (2 * r == my && (q & 1)))) {
            r = my - r;
            sign ^= SIGN64;
            q++;
        } else if (ex == ey - 1 && r > my) {
            r = 2 * my - r;
            sign ^= SIGN64;
            q++;
        }
    }
    *quo = q;
    return pack_exact(sign, r, ex);
}

double N2D_M(fmod)(double x, double y)
{
    u32 q;
    return reduce(x, y, 0, &q);
}

double N2D_M(remainder)(double x, double y)
{
    u32 q;
    return reduce(x, y, 1, &q);
}

double N2D_M(remquo)(double x, double y, int *quo)
{
    u32 q;
    double r = reduce(x, y, 1, &q);

    q &= 0x7FFFFFFFu;
    *quo = is_neg(x) != is_neg(y) ? -(int)q : (int)q;
    return r;
}
