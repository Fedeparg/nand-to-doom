/* binary64 arithmetic and comparisons.
 * Relies on the compiler to inline: 32-bit operations, 64-bit add/subtract,
 * logic and copies. 64-bit multiply, divide, shift and compare may be inline or
 * calls into int64.c, which calls nothing, so there is no recursion. No double
 * operation is used: values are handled as bit patterns. */
#include "fp.h"

static u64 add64(u64 a, u64 b)
{
    u64 aa = a & ~F64_SIGN, ab = b & ~F64_SIGN;
    u64 ma, mb, sig;
    int ea, eb, s;

    if (aa > F64_INF || ab > F64_INF)
        return F64_QNAN;
    if (aa == F64_INF)
        return (ab == F64_INF && a != b) ? F64_QNAN : a;
    if (ab == F64_INF)
        return b;
    if (ab == 0)
        return aa == 0 ? a & b : a; /* -0 only for (-0) + (-0) */
    if (aa == 0)
        return b;
    if (ab > aa) { /* make |a| >= |b| */
        u64 t = a;
        a = b;
        b = t;
        t = aa;
        aa = ab;
        ab = t;
    }
    ea = (int)(aa >> 52);
    eb = (int)(ab >> 52);
    ma = aa & F64_FRAC;
    mb = ab & F64_FRAC;
    if (ea) ma |= F64_FRAC + 1; else ea = 1;
    if (eb) mb |= F64_FRAC + 1; else eb = 1;
    ma <<= 10;
    mb = shr_sticky64(mb << 10, ea - eb);
    if ((a ^ b) & F64_SIGN) {
        sig = ma - mb;
        if (sig == 0)
            return 0; /* exact cancellation is +0 */
    } else {
        sig = ma + mb;
        if (sig & F64_SIGN) {
            sig = (sig >> 1) | (sig & 1u);
            ea++;
        }
    }
    s = clz64(sig) - 1;
    return pack64(a & F64_SIGN, ea - s, sig << s);
}

/* High 64 bits of x * y, with bit 0 also set if any lower bit is. */
static u64 mulhi_sticky(u64 x, u64 y)
{
    rt_dw a, b, ll, lh, hl, mid;
    u64 hi;

    a.w = x;
    b.w = y;
    ll.w = (u64)a.s.lo * b.s.lo;
    lh.w = (u64)a.s.lo * b.s.hi;
    hl.w = (u64)a.s.hi * b.s.lo;
    mid.w = (u64)ll.s.hi + lh.s.lo + hl.s.lo;
    hi = (u64)a.s.hi * b.s.hi;
    hi += (u64)lh.s.hi + hl.s.hi + mid.s.hi;
    return hi | ((mid.s.lo | ll.s.lo) != 0);
}

static u64 mul64(u64 a, u64 b)
{
    u64 aa = a & ~F64_SIGN, ab = b & ~F64_SIGN, sign = (a ^ b) & F64_SIGN;
    u64 ma, mb, sig;
    int ea, eb, e;

    if (aa > F64_INF || ab > F64_INF)
        return F64_QNAN;
    if (aa == F64_INF || ab == F64_INF)
        return (aa == 0 || ab == 0) ? F64_QNAN : sign | F64_INF;
    if (aa == 0 || ab == 0)
        return sign;
    ma = unpack64(aa, &ea);
    mb = unpack64(ab, &eb);
    sig = mulhi_sticky(ma << 10, mb << 11); /* in [2^61, 2^63) */
    e = ea + eb - 1022;
    if (!(sig >> 62)) {
        sig <<= 1;
        e--;
    }
    return pack64(sign, e, sig);
}

static u64 div64(u64 a, u64 b)
{
    u64 aa = a & ~F64_SIGN, ab = b & ~F64_SIGN, sign = (a ^ b) & F64_SIGN;
    u64 ma, mb, q, rem;
    int ea, eb, e, i;

    if (aa > F64_INF || ab > F64_INF)
        return F64_QNAN;
    if (aa == F64_INF)
        return ab == F64_INF ? F64_QNAN : sign | F64_INF;
    if (ab == F64_INF)
        return sign;
    if (ab == 0)
        return aa == 0 ? F64_QNAN : sign | F64_INF;
    if (aa == 0)
        return sign;
    ma = unpack64(aa, &ea);
    mb = unpack64(ab, &eb);
    e = ea - eb + 1023;
    if (ma < mb) {
        ma <<= 1;
        e--;
    }
    /* long division: integer bit 1, then five 11-bit quotient digits. The
     * remainder stays below mb < 2^53, so rem << 11 fits. */
    q = 1;
    rem = ma - mb;
    for (i = 0; i < 5; i++) {
        u64 t = rem << 11;
        u64 d = t / mb;
        rem = t - d * mb;
        q = (q << 11) | d;
    }
    return pack64(sign, e, (q << 7) | (rem != 0));
}

/* -1, 0 or 1 for a <, ==, > b; "unordered" if either is a NaN. */
static int cmp64(u64 a, u64 b, int unordered)
{
    if ((a & ~F64_SIGN) > F64_INF || (b & ~F64_SIGN) > F64_INF)
        return unordered;
    if (a == b || ((a | b) & ~F64_SIGN) == 0)
        return 0;
    if ((a ^ b) & F64_SIGN)
        return (a & F64_SIGN) ? -1 : 1;
    return ((a < b) != ((a & F64_SIGN) != 0)) ? -1 : 1;
}

double __adddf3(double a, double b)
{
    return from64(add64(bits64(a), bits64(b)));
}
double __subdf3(double a, double b)
{
    return from64(add64(bits64(a), bits64(b) ^ F64_SIGN));
}
double __muldf3(double a, double b)
{
    return from64(mul64(bits64(a), bits64(b)));
}
double __divdf3(double a, double b)
{
    return from64(div64(bits64(a), bits64(b)));
}
double __negdf2(double a) { return from64(bits64(a) ^ F64_SIGN); }

/* libgcc conventions: see fp32.c. */
int __eqdf2(double a, double b) { return cmp64(bits64(a), bits64(b), 1); }
int __nedf2(double a, double b) { return cmp64(bits64(a), bits64(b), 1); }
int __ltdf2(double a, double b) { return cmp64(bits64(a), bits64(b), 1); }
int __ledf2(double a, double b) { return cmp64(bits64(a), bits64(b), 1); }
int __gtdf2(double a, double b) { return cmp64(bits64(a), bits64(b), -1); }
int __gedf2(double a, double b) { return cmp64(bits64(a), bits64(b), -1); }
int __unorddf2(double a, double b)
{
    return (bits64(a) & ~F64_SIGN) > F64_INF || (bits64(b) & ~F64_SIGN) > F64_INF;
}
