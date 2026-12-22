/* binary32 arithmetic and comparisons.
 * Relies on the compiler to inline: 32-bit operations, 64-bit add/subtract,
 * logic and copies. 64-bit multiply, divide, shift and compare may be inline or
 * calls into int64.c, which calls nothing, so there is no recursion. No float
 * operation is used: values are handled as bit patterns. */
#include "fp.h"

static u32 add32(u32 a, u32 b)
{
    u32 aa = a & ~F32_SIGN, ab = b & ~F32_SIGN;
    u32 ma, mb, sig;
    int ea, eb, s;

    if (aa > F32_INF || ab > F32_INF)
        return F32_QNAN;
    if (aa == F32_INF)
        return (ab == F32_INF && a != b) ? F32_QNAN : a;
    if (ab == F32_INF)
        return b;
    if (ab == 0)
        return aa == 0 ? a & b : a; /* -0 only for (-0) + (-0) */
    if (aa == 0)
        return b;
    if (ab > aa) { /* make |a| >= |b| */
        u32 t = a;
        a = b;
        b = t;
        t = aa;
        aa = ab;
        ab = t;
    }
    ea = (int)(aa >> 23);
    eb = (int)(ab >> 23);
    ma = aa & 0x007FFFFFu;
    mb = ab & 0x007FFFFFu;
    if (ea) ma |= 0x00800000u; else ea = 1;
    if (eb) mb |= 0x00800000u; else eb = 1;
    ma <<= 7;
    mb = shr_sticky32(mb << 7, ea - eb);
    if ((a ^ b) & F32_SIGN) {
        sig = ma - mb;
        if (sig == 0)
            return 0; /* exact cancellation is +0 */
    } else {
        sig = ma + mb;
        if (sig & 0x80000000u) {
            sig = (sig >> 1) | (sig & 1u);
            ea++;
        }
    }
    s = rt_clz32(sig) - 1;
    return pack32(a & F32_SIGN, ea - s, sig << s);
}

static u32 mul32(u32 a, u32 b)
{
    u32 aa = a & ~F32_SIGN, ab = b & ~F32_SIGN, sign = (a ^ b) & F32_SIGN;
    u32 ma, mb, sig;
    int ea, eb, e;
    rt_dw p;

    if (aa > F32_INF || ab > F32_INF)
        return F32_QNAN;
    if (aa == F32_INF || ab == F32_INF)
        return (aa == 0 || ab == 0) ? F32_QNAN : sign | F32_INF;
    if (aa == 0 || ab == 0)
        return sign;
    ma = unpack32(aa, &ea);
    mb = unpack32(ab, &eb);
    p.w = (u64)ma * mb; /* in [2^46, 2^48) */
    sig = (p.s.hi << 16) | (p.s.lo >> 16) | ((p.s.lo & 0xFFFFu) != 0);
    e = ea + eb - 127;
    if (sig & 0x80000000u) {
        sig = (sig >> 1) | (sig & 1u);
        e++;
    }
    return pack32(sign, e, sig);
}

static u32 div32(u32 a, u32 b)
{
    u32 aa = a & ~F32_SIGN, ab = b & ~F32_SIGN, sign = (a ^ b) & F32_SIGN;
    u32 ma, mb, sig, rem;
    int ea, eb, e;
    rt_dw n, q;

    if (aa > F32_INF || ab > F32_INF)
        return F32_QNAN;
    if (aa == F32_INF)
        return ab == F32_INF ? F32_QNAN : sign | F32_INF;
    if (ab == F32_INF)
        return sign;
    if (ab == 0)
        return aa == 0 ? F32_QNAN : sign | F32_INF;
    if (aa == 0)
        return sign;
    ma = unpack32(aa, &ea);
    mb = unpack32(ab, &eb);
    n.s.hi = ma >> 1; /* n = ma << 31 */
    n.s.lo = ma << 31;
    q.w = n.w / mb; /* in (2^30, 2^32) */
    rem = n.s.lo - q.s.lo * mb;
    sig = q.s.lo;
    e = ea - eb + 126;
    if (sig & 0x80000000u) {
        sig = (sig >> 1) | (sig & 1u);
        e++;
    }
    return pack32(sign, e, sig | (rem != 0));
}

/* -1, 0 or 1 for a <, ==, > b; "unordered" if either is a NaN. */
static int cmp32(u32 a, u32 b, int unordered)
{
    if ((a & ~F32_SIGN) > F32_INF || (b & ~F32_SIGN) > F32_INF)
        return unordered;
    if (a == b || ((a | b) & ~F32_SIGN) == 0)
        return 0;
    if ((a ^ b) & F32_SIGN)
        return (a & F32_SIGN) ? -1 : 1;
    return ((a < b) != ((a & F32_SIGN) != 0)) ? -1 : 1;
}

float __addsf3(float a, float b) { return from32(add32(bits32(a), bits32(b))); }
float __subsf3(float a, float b)
{
    return from32(add32(bits32(a), bits32(b) ^ F32_SIGN));
}
float __mulsf3(float a, float b) { return from32(mul32(bits32(a), bits32(b))); }
float __divsf3(float a, float b) { return from32(div32(bits32(a), bits32(b))); }
float __negsf2(float a) { return from32(bits32(a) ^ F32_SIGN); }

/* libgcc conventions: GCC only tests the sign / zeroness of these results, and
 * the value returned for unordered operands makes that test fail. */
int __eqsf2(float a, float b) { return cmp32(bits32(a), bits32(b), 1); }
int __nesf2(float a, float b) { return cmp32(bits32(a), bits32(b), 1); }
int __ltsf2(float a, float b) { return cmp32(bits32(a), bits32(b), 1); }
int __lesf2(float a, float b) { return cmp32(bits32(a), bits32(b), 1); }
int __gtsf2(float a, float b) { return cmp32(bits32(a), bits32(b), -1); }
int __gesf2(float a, float b) { return cmp32(bits32(a), bits32(b), -1); }
int __unordsf2(float a, float b)
{
    return (bits32(a) & ~F32_SIGN) > F32_INF || (bits32(b) & ~F32_SIGN) > F32_INF;
}
