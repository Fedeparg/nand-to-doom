/* 64-bit integer helpers. This is the bottom layer of the runtime: the soft
 * float files may call into it, it calls nothing.
 * Relies on the compiler to inline: 32-bit operations only (including multiply,
 * divide and remainder), plus copying 64-bit values through memory/registers.
 * No 64-bit arithmetic, shift or comparison operator appears here. */
#include "rt.h"

static inline rt_dw split(u64 w)
{
    rt_dw d;
    d.w = w;
    return d;
}

static inline rt_dw join(u32 hi, u32 lo)
{
    rt_dw d;
    d.s.hi = hi;
    d.s.lo = lo;
    return d;
}

static inline rt_dw sub64(rt_dw a, rt_dw b)
{
    return join(a.s.hi - b.s.hi - (a.s.lo < b.s.lo), a.s.lo - b.s.lo);
}

static inline rt_dw neg64(rt_dw a)
{
    return sub64(join(0, 0), a);
}

static inline int ult64(rt_dw a, rt_dw b)
{
    return a.s.hi < b.s.hi || (a.s.hi == b.s.hi && a.s.lo < b.s.lo);
}

/* 32 x 32 -> 64 from four 16 x 16 products. */
static inline rt_dw mul32wide(u32 a, u32 b)
{
    u32 al = a & 0xFFFFu, ah = a >> 16;
    u32 bl = b & 0xFFFFu, bh = b >> 16;
    u32 ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
    u32 mid = (ll >> 16) + (lh & 0xFFFFu) + (hl & 0xFFFFu);

    return join(hh + (lh >> 16) + (hl >> 16) + (mid >> 16),
                (mid << 16) | (ll & 0xFFFFu));
}

long long __muldi3(long long a, long long b)
{
    rt_dw x = split((u64)a), y = split((u64)b);
    rt_dw p = mul32wide(x.s.lo, y.s.lo);

    p.s.hi += x.s.lo * y.s.hi + x.s.hi * y.s.lo;
    return (s64)p.w;
}

/* (hi:lo) / d for hi < d, so that the quotient fits 32 bits. Schoolbook long
 * division with 16-bit digits on a normalised divisor (Knuth, algorithm D). */
static u32 div64by32(u32 hi, u32 lo, u32 d, u32 *rem)
{
    int s = rt_clz32(d);
    u32 dh, dl, next[2], q = 0;
    int i;

    if (s) {
        d <<= s;
        hi = (hi << s) | (lo >> (32 - s));
        lo <<= s;
    }
    dh = d >> 16;
    dl = d & 0xFFFFu;
    next[0] = lo >> 16;
    next[1] = lo & 0xFFFFu;

    for (i = 0; i < 2; i++) {
        /* one digit of (hi * 2^16 + next[i]) / d */
        u32 qd = hi / dh;
        u32 r = hi % dh;

        while (qd > 0xFFFFu || qd * dl > ((r << 16) | next[i])) {
            qd--;
            r += dh;
            if (r > 0xFFFFu)
                break;
        }
        /* the true remainder is below d, so arithmetic mod 2^32 is exact */
        hi = ((hi << 16) | next[i]) - qd * d;
        q = (q << 16) | qd;
    }
    *rem = hi >> s;
    return q;
}

/* Unsigned quotient and remainder. Division by zero (undefined in C) yields an
 * all-ones quotient and the dividend as remainder, like the DIVU instruction. */
static rt_dw udivmod(rt_dw n, rt_dw d, rt_dw *rem)
{
    u32 r, q, v1, q1;
    int s;
    rt_dw p;

    if (d.s.hi == 0) {
        u32 qh = 0, nh = n.s.hi;

        if (d.s.lo == 0) {
            *rem = n;
            return join(0xFFFFFFFFu, 0xFFFFFFFFu);
        }
        if (nh == 0) {
            *rem = join(0, n.s.lo % d.s.lo);
            return join(0, n.s.lo / d.s.lo);
        }
        if (nh >= d.s.lo) {
            qh = nh / d.s.lo;
            nh %= d.s.lo;
        }
        q = div64by32(nh, n.s.lo, d.s.lo, &r);
        *rem = join(0, r);
        return join(qh, q);
    }
    if (ult64(n, d)) {
        *rem = n;
        return join(0, 0);
    }
    /* Divisor of 33..64 bits: the quotient fits 32 bits. Estimate it from the
     * top 32 bits of the normalised divisor; after one decrement the estimate
     * is exact or one too small (Warren, Hacker's Delight, s.9-5). */
    s = rt_clz32(d.s.hi);
    v1 = s ? (d.s.hi << s) | (d.s.lo >> (32 - s)) : d.s.hi;
    q1 = div64by32(n.s.hi >> 1, (n.s.lo >> 1) | (n.s.hi << 31), v1, &r);
    q = q1 >> (31 - s);
    if (q != 0)
        q--;
    p = mul32wide(q, d.s.lo);
    p.s.hi += q * d.s.hi;
    p = sub64(n, p);
    if (!ult64(p, d)) {
        q++;
        p = sub64(p, d);
    }
    *rem = p;
    return join(0, q);
}

/* Signed division truncating toward zero; INT64_MIN / -1 wraps. */
static rt_dw sdivmod(rt_dw n, rt_dw d, rt_dw *rem)
{
    int nneg = (int)(n.s.hi >> 31);
    int dneg = (int)(d.s.hi >> 31);
    rt_dw q, r;

    q = udivmod(nneg ? neg64(n) : n, dneg ? neg64(d) : d, &r);
    *rem = nneg ? neg64(r) : r;
    return (nneg != dneg) ? neg64(q) : q;
}

unsigned long long __udivmoddi4(unsigned long long a, unsigned long long b,
                                unsigned long long *rem)
{
    rt_dw r;
    rt_dw q = udivmod(split(a), split(b), &r);

    if (rem)
        *rem = r.w;
    return q.w;
}

unsigned long long __udivdi3(unsigned long long a, unsigned long long b)
{
    rt_dw r;
    return udivmod(split(a), split(b), &r).w;
}

unsigned long long __umoddi3(unsigned long long a, unsigned long long b)
{
    rt_dw r;
    udivmod(split(a), split(b), &r);
    return r.w;
}

long long __divmoddi4(long long a, long long b, long long *rem)
{
    rt_dw r;
    rt_dw q = sdivmod(split((u64)a), split((u64)b), &r);

    if (rem)
        *rem = (s64)r.w;
    return (s64)q.w;
}

long long __divdi3(long long a, long long b)
{
    rt_dw r;
    return (s64)sdivmod(split((u64)a), split((u64)b), &r).w;
}

long long __moddi3(long long a, long long b)
{
    rt_dw r;
    sdivmod(split((u64)a), split((u64)b), &r);
    return (s64)r.w;
}

/* Shift counts outside 0..63 are undefined in C; they are taken mod 64. */
long long __ashldi3(long long a, int n)
{
    rt_dw x = split((u64)a);

    n &= 63;
    if (n >= 32)
        x = join(x.s.lo << (n - 32), 0);
    else if (n)
        x = join((x.s.hi << n) | (x.s.lo >> (32 - n)), x.s.lo << n);
    return (s64)x.w;
}

long long __lshrdi3(long long a, int n)
{
    rt_dw x = split((u64)a);

    n &= 63;
    if (n >= 32)
        x = join(0, x.s.hi >> (n - 32));
    else if (n)
        x = join(x.s.hi >> n, (x.s.lo >> n) | (x.s.hi << (32 - n)));
    return (s64)x.w;
}

long long __ashrdi3(long long a, int n)
{
    rt_dw x = split((u64)a);
    u32 sign = 0u - (x.s.hi >> 31);

    n &= 63;
    if (n >= 32) {
        u32 lo = x.s.hi >> (n - 32);
        if (n > 32)
            lo |= sign << (64 - n);
        x = join(sign, lo);
    } else if (n) {
        x = join((x.s.hi >> n) | (sign << (32 - n)),
                 (x.s.lo >> n) | (x.s.hi << (32 - n)));
    }
    return (s64)x.w;
}

/* 0 if a < b, 1 if equal, 2 if greater. */
int __ucmpdi2(unsigned long long a, unsigned long long b)
{
    rt_dw x = split(a), y = split(b);

    if (ult64(x, y))
        return 0;
    return ult64(y, x) ? 2 : 1;
}

int __cmpdi2(long long a, long long b)
{
    rt_dw x = split((u64)a), y = split((u64)b);

    /* flipping the sign bits maps signed order onto unsigned order */
    x.s.hi ^= 0x80000000u;
    y.s.hi ^= 0x80000000u;
    if (ult64(x, y))
        return 0;
    return ult64(y, x) ? 2 : 1;
}

long long __negdi2(long long a)
{
    return (s64)neg64(split((u64)a)).w;
}
