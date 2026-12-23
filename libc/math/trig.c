/* sin, cos, tan.
 * Reduction is one integer path for every |x| > pi/4: the significand times a
 * 192-bit window of 2/pi gives x * 2/pi modulo 4 (Payne-Hanek). */
#include "internal.h"
#include "tables.h"

#define PIO4_BITS 0x3FE921FB54442D18ULL

/* 64x64 -> 128 */
static void mul128(u64 a, u64 b, u64 *hi, u64 *lo)
{
    u64 al = (u32)a, ah = a >> 32, bl = (u32)b, bh = b >> 32;
    u64 ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
    u64 mid = (ll >> 32) + (u32)lh + (u32)hl;

    *lo = (mid << 32) | (u32)ll;
    *hi = hh + (lh >> 32) + (hl >> 32) + (mid >> 32);
}

/* x = q pi/2 + r with |r| <= pi/4 (finite |x| > pi/4); returns q mod 4 */
static int rem_pio2(double x, dd *r)
{
    u64 ax = abits(x), m = (ax & FRAC64) | (FRAC64 + 1), t, c;
    u64 a, b, d, ph, pl;
    int p = (int)(ax >> 52) - 1075 - 2 + 64; /* first table bit needed */
    int wi = p >> 5, sh = p & 31, k, quad, negr, z = 0, lz;
    u32 w[6], res[6], ml = (u32)m, mh = (u32)(m >> 32);
    double hi, lo;

    for (k = 0; k < 6; k++) { /* w[0] is the least significant word */
        u32 v = two_over_pi[wi + 5 - k];
        if (sh)
            v = (v << sh) | (two_over_pi[wi + 6 - k] >> (32 - sh));
        w[k] = v;
    }
    c = 0;
    for (k = 0; k < 6; k++) {
        t = (u64)ml * w[k] + c;
        res[k] = (u32)t;
        c = t >> 32;
    }
    c = 0;
    for (k = 0; k < 5; k++) {
        t = (u64)mh * w[k] + res[k + 1] + c;
        res[k + 1] = (u32)t;
        c = t >> 32;
    }
    /* res * 2^-190 = x * 2/pi modulo 4 */
    quad = (int)(res[5] >> 30);
    a = ((u64)res[5] << 34) | ((u64)res[4] << 2) | (res[3] >> 30);
    b = ((u64)res[3] << 34) | ((u64)res[2] << 2) | (res[1] >> 30);
    d = ((u64)res[1] << 34) | ((u64)res[0] << 2);
    negr = (int)(a >> 63);
    if (negr) { /* nearest multiple: fraction becomes 1 - fraction */
        quad++;
        d = ~d + 1;
        b = ~b + (d == 0);
        a = ~a + (d == 0 && b == 0);
    }
    if (a == 0) {
        a = b;
        b = d;
        z = 64;
    }
    lz = clz64(a);
    if (lz)
        a = (a << lz) | (b >> (64 - lz));
    z += lz;
    mul128(a, PIO2_Q63, &ph, &pl);
    if (!(ph >> 63)) {
        ph = (ph << 1) | (pl >> 63);
        pl <<= 1;
        z++;
    }
    /* r = (ph:pl) * 2^(-127 - z), split into two doubles */
    hi = from_bits(((u64)(u32)(1023 - z) << 52) + ((ph >> 11) & FRAC64));
    lo = (double)(((ph & 0x7FF) << 42) | (pl >> 22)) * pow2i(-z - 105);
    if (negr != is_neg(x)) {
        hi = -hi;
        lo = -lo;
    }
    r->hi = hi;
    r->lo = lo;
    return (is_neg(x) ? -quad : quad) & 3;
}

#define SINPOLY(z) \
    (SINP0 + (z) * (SINP1 + (z) * (SINP2 + (z) * (SINP3 \
     + (z) * (SINP4 + (z) * SINP5)))))
#define COSPOLY(z) \
    (COSP0 + (z) * (COSP1 + (z) * (COSP2 + (z) * (COSP3 \
     + (z) * (COSP4 + (z) * COSP5)))))

static double ksin(dd r)
{
    double z = r.hi * r.hi;

    return r.hi + (z * r.hi * SINPOLY(z) + r.lo * (1.0 - 0.5 * z));
}

static double kcos(dd r)
{
    double z = r.hi * r.hi, hz = 0.5 * z, w = 1.0 - hz;

    return w + (((1.0 - w) - hz) + (z * z * COSPOLY(z) - r.hi * r.lo));
}

static int reduce(double x, dd *r)
{
    if (abits(x) <= PIO4_BITS) {
        r->hi = x;
        r->lo = 0.0;
        return 0;
    }
    return rem_pio2(x, r);
}

double N2D_M(sin)(double x)
{
    u64 a = abits(x);
    dd r;
    int q;

    if (a >= INF64)
        return qnan();
    if (a < 0x3E40000000000000ULL) /* 2^-27 */
        return x;
    q = reduce(x, &r);
    return neg_if(q >> 1, q & 1 ? kcos(r) : ksin(r));
}

double N2D_M(cos)(double x)
{
    u64 a = abits(x);
    dd r;
    int q;

    if (a >= INF64)
        return qnan();
    if (a < 0x3E40000000000000ULL)
        return 1.0;
    q = reduce(x, &r);
    return neg_if(((q + 1) >> 1) & 1, q & 1 ? ksin(r) : kcos(r));
}

double N2D_M(tan)(double x)
{
    u64 a = abits(x);
    double z, hz, w;
    dd r, s, c, p, t;
    int q;

    if (a >= INF64)
        return qnan();
    if (a < 0x3E40000000000000ULL)
        return x;
    q = reduce(x, &r);
    /* sine and cosine as double-doubles, then one accurate division */
    p = two_prod(r.hi, r.hi);
    z = p.hi;
    s = fast_sum(r.hi, z * r.hi * SINPOLY(z) + r.lo * (1.0 - 0.5 * z));
    hz = 0.5 * z;
    w = 1.0 - hz;
    c = fast_sum(w, ((1.0 - w) - hz) - 0.5 * p.lo
                    + (z * z * COSPOLY(z) - r.hi * r.lo));
    if (q & 1) {
        t = dd_div(c, s);
        return -t.hi;
    }
    t = dd_div(s, c);
    return t.hi;
}
