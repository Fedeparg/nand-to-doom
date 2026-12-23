/* sqrt/sqrtf (integer, correctly rounded), cbrt, hypot. */
#include "internal.h"
#include "tables.h"

static inline u32 mulhi(u32 a, u32 b) { return (u32)(((u64)a * b) >> 32); }

/* 1/sqrt(a) in Q31, about 26 good bits; a in [1, 4) given in Q30 */
static u32 rsqrt_q31(u32 a)
{
    u32 r = rsqrt_tab[(a >> 25) - 32];
    int i;

    for (i = 0; i < 2; i++) /* Newton: r (3 - a r^2) / 2 */
        r = mulhi(r, (3u << 28) - mulhi(a, mulhi(r, r))) << 3;
    return r;
}

double N2D_M(sqrt)(double x)
{
    u64 u = bits(x), m, n, q, d;
    u32 a, r, s;
    s64 rem;
    int e;

    if ((u & ~SIGN64) == 0 || u == INF64)
        return x;
    if (u > INF64) /* negative, or NaN */
        return qnan();
    m = unpack(u, &e);
    e -= 1023;
    if (e & 1) {
        m <<= 1;
        e--;
    }
    a = (u32)(m >> 22);
    r = rsqrt_q31(a);
    s = mulhi(a, r) << 2; /* sqrt(a) in Q31 */
    /* one more Newton step on the root, in 64 bits */
    d = (m << 10) - (u64)s * s;
    q = ((u64)s << 21) + (u64)(((s64)(s32)((s64)d >> 12) * (s64)r) >> 30);
    n = m << 52; /* modulo 2^64; the remainder below is small */
    rem = (s64)(n - q * q);
    while (rem < 0) {
        q--;
        rem += (s64)(2 * q + 1);
    }
    while (rem > (s64)(2 * q)) {
        rem -= (s64)(2 * q + 1);
        q++;
    }
    if (rem > (s64)q) /* above the midpoint; a tie is impossible */
        q++;
    return from_bits(((u64)(u32)(e / 2 + 1022) << 52) + q);
}

float N2D_M(sqrtf)(float x)
{
    u32 u = bitsf(x), m, a, q;
    s64 rem;
    int e;

    if ((u & ~SIGN32) == 0 || u == INF32)
        return x;
    if (u > INF32)
        return from_bitsf(QNAN32);
    e = (int)(u >> 23);
    m = u & 0x007FFFFFu;
    if (e == 0) {
        int sh = clz64(m) - 40;
        m <<= sh;
        e = 1 - sh;
    } else {
        m |= 0x00800000u;
    }
    e -= 127;
    if (e & 1) {
        m <<= 1;
        e--;
    }
    a = m << 7;
    q = (mulhi(a, rsqrt_q31(a)) << 2) >> 8; /* sqrt(a) in Q23 */
    rem = (s64)(((u64)m << 23) - (u64)q * q);
    while (rem < 0) {
        q--;
        rem += 2 * (s64)q + 1;
    }
    while (rem > 2 * (s64)q) {
        rem -= 2 * (s64)q + 1;
        q++;
    }
    if (rem > (s64)q)
        q++;
    return from_bitsf(((u32)(e / 2 + 126) << 23) + q);
}

double N2D_M(cbrt)(double x)
{
    u64 a = abits(x), m;
    double v, y, y3;
    int e, k, j;

    if (a == 0 || a >= INF64)
        return x + x;
    m = unpack(a, &e);
    e += 3 * 1000 - 1023; /* non-negative */
    k = e / 3;
    j = e - 3 * k;
    k -= 1000;
    v = from_bits(((u64)(u32)(1023 + j) << 52) | (m & FRAC64));
    y = (double)cbrt_tab[16 * j + (int)((m >> 48) & 15)];
    y3 = y * y * y;
    y += y * (v - y3) / (y3 + y3 + v);
    y = from_bits(bits(y) & ~0x7FFFFFFULL); /* y * y is now exact */
    y3 = y * y * y;
    y += y * (v - y3) / (y3 + y3 + v);
    y = from_bits(bits(y) + ((u64)(s64)k << 52));
    return neg_if(is_neg(x), y);
}

double N2D_M(hypot)(double x, double y)
{
    u64 a = abits(x), b = abits(y), t;
    double u, v, s, c;
    dd p, q, h;
    int n;

    if (a == INF64 || b == INF64)
        return inf();
    if (a > INF64 || b > INF64)
        return qnan();
    if (b > a) {
        t = a;
        a = b;
        b = t;
    }
    u = from_bits(a);
    v = from_bits(b);
    if (b == 0 || (a >> 52) - (b >> 52) > 60)
        return u + v;
    n = 0;
    if ((a >> 52) > 1523) {
        n = 600;
        u *= pow2i(-600);
        v *= pow2i(-600);
    } else if ((a >> 52) < 523) {
        n = -600;
        u *= pow2i(600);
        v *= pow2i(600);
    }
    p = two_prod(u, u);
    q = two_prod(v, v);
    h = fast_sum(p.hi, q.hi);
    h.lo += p.lo + q.lo;
    s = N2D_M(sqrt)(h.hi);
    p = two_prod(s, s);
    c = (((h.hi - p.hi) - p.lo) + h.lo) / (s + s);
    return N2D_M(__n2d_pack)(s, c, n);
}
