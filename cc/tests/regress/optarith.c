/* Strength reduction and constant folding against the real operations: every operation
 * is done with the operand as a constant and again with values the compiler cannot see. */
#include <stdio.h>

typedef unsigned int u32;
typedef unsigned long long u64;
typedef long long s64;

static u32 seed = 12345;
static int bad;

static u32 rnd(void)
{
    seed = seed * 1103515245u + 12345u;
    return (seed >> 16) ^ (seed << 11);
}

static const u32 edge[] = {
    0, 1, 2, 3, 5, 6, 7, 9, 10, 11, 99, 100, 101, 127, 128, 129, 255, 256, 641, 1000, 4095, 4096,
    32767, 32768, 65535, 65536, 0x7ffffffe, 0x7fffffff, 0x80000000u, 0x80000001u, 0x80000002u,
    0xfffffffeu, 0xffffffffu, 0xffffff9cu, 0xffff0000u, 0xffff8000u, 0xfffff800u, 0xfffff7ffu
};
#define NEDGE (int)(sizeof edge / sizeof edge[0])

static u32 input(int i)
{
    u32 r;
    if (i < NEDGE)
        return edge[i];
    r = rnd();
    return i & 1 ? r : r >> (rnd() & 31);
}

static void differ(const char *what, u32 k, u32 x, u64 got, u64 want)
{
    if (bad++ < 20)
        printf("%s: k %08x x %08x: %08x%08x, not %08x%08x\n", what, k, x,
               (u32)(got >> 32), (u32)got, (u32)(want >> 32), (u32)want);
}

#define CHECK(what, k, x, e, ref) do { \
        u64 got_ = (u64)(e), want_ = (u64)(ref); \
        if (got_ != want_) differ(what, (u32)(k), (u32)(x), got_, want_); } while (0)

/* k: a constant; v: the same value, read at run time */
#define ONE(k) \
static void with_##k(void) \
{ \
    volatile u32 vk = (u32)K_##k; \
    int i; \
    for (i = 0; i < 160; i++) { \
        u32 x = input(i), v = vk; \
        int sx = (int)x, sv = (int)v; \
        u64 w = (u64)rnd() << 32 | x; \
        CHECK("*", v, x, x * (u32)K_##k, x * v); \
        CHECK("u/", v, x, x / (u32)K_##k, x / v); \
        CHECK("u%", v, x, x % (u32)K_##k, x % v); \
        if (!(x == 0x80000000u && v == 0xffffffffu)) { \
            CHECK("s/", v, x, sx / (int)K_##k, sx / sv); \
            CHECK("s%", v, x, sx % (int)K_##k, sx % sv); \
            CHECK("s%==0", v, x, sx % (int)K_##k == 0, sx % sv == 0); \
        } \
        CHECK("+", v, x, x + (u32)K_##k, x + v); \
        CHECK("-", v, x, x - (u32)K_##k, x - v); \
        CHECK("k-", v, x, (u32)K_##k - x, v - x); \
        CHECK("&", v, x, x & (u32)K_##k, x & v); \
        CHECK("|", v, x, x | (u32)K_##k, x | v); \
        CHECK("^", v, x, x ^ (u32)K_##k, x ^ v); \
        CHECK("u<", v, x, x < (u32)K_##k, x < v); \
        CHECK("u<=", v, x, x <= (u32)K_##k, x <= v); \
        CHECK("u>", v, x, x > (u32)K_##k, x > v); \
        CHECK("u>=", v, x, x >= (u32)K_##k, x >= v); \
        CHECK("s<", v, x, sx < (int)K_##k, sx < sv); \
        CHECK("s<=", v, x, sx <= (int)K_##k, sx <= sv); \
        CHECK("s>", v, x, sx > (int)K_##k, sx > sv); \
        CHECK("s>=", v, x, sx >= (int)K_##k, sx >= sv); \
        CHECK("==", v, x, x == (u32)K_##k ? 7 : 8, x == v ? 7 : 8); \
        CHECK("<<", v, x, x << ((u32)K_##k & 31), x << (v & 31)); \
        CHECK("u>>", v, x, x >> ((u32)K_##k & 31), x >> (v & 31)); \
        CHECK("s>>", v, x, sx >> ((u32)K_##k & 31), sx >> (v & 31)); \
        CHECK("<<>>", v, x, x << ((u32)K_##k & 31) >> 20, x << (v & 31) >> 20); \
        CHECK("ll*", v, x, w * (u32)K_##k, w * v); \
        CHECK("ll/", v, x, w / (u32)K_##k, w / v); \
        CHECK("ll%", v, x, w % (u32)K_##k, w % v); \
        CHECK("ll<<", v, x, w << ((u32)K_##k & 63), w << (v & 63)); \
        CHECK("llu>>", v, x, w >> ((u32)K_##k & 63), w >> (v & 63)); \
        CHECK("lls>>", v, x, (s64)w >> ((u32)K_##k & 63), (s64)w >> (v & 63)); \
        CHECK("ll<", v, x, w < (u64)K_##k, w < (u64)(K_##k + (v - v))); \
        CHECK("mulh", v, x, (s64)sx * (int)K_##k >> 32, (s64)sx * sv >> 32); \
        CHECK("mulhu", v, x, (u64)x * (u32)K_##k >> 32, (u64)x * v >> 32); \
        CHECK("fixmul", v, x, (int)((s64)sx * (int)K_##k >> 16), (int)((s64)sx * sv >> 16)); \
        CHECK("s8", v, x, (signed char)(x + (u32)K_##k), (signed char)(x + v)); \
        CHECK("u16", v, x, (unsigned short)(x * (u32)K_##k), (unsigned short)(x * v)); \
        if (x < (u32)K_##k) CHECK("br u<", v, x, 1, x < v); else CHECK("br u<", v, x, 0, x < v); \
        if (sx > (int)K_##k) CHECK("br s>", v, x, 1, sx > sv); else CHECK("br s>", v, x, 0, sx > sv); \
    } \
}

#define LIST(X) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11) X(12) X(13) X(14) \
    X(15) X(16) X(17) X(18) X(19) X(20) X(21) X(22) X(23) X(24) X(25) X(26) X(27) X(28)
#define K_1 1
#define K_2 2
#define K_3 3
#define K_4 5
#define K_5 7
#define K_6 10
#define K_7 11
#define K_8 25
#define K_9 60
#define K_10 100
#define K_11 125
#define K_12 128
#define K_13 641
#define K_14 1000
#define K_15 2047
#define K_16 2048
#define K_17 4096
#define K_18 65535
#define K_19 65537
#define K_20 1000000007
#define K_21 0x7fffffff
#define K_22 0x80000000u
#define K_23 0x80000001u
#define K_24 0xffffffffu
#define K_25 0xfffffffeu
#define K_26 0xfffffff9u
#define K_27 0xffffff80u
#define K_28 0xaaaaaaabu
LIST(ONE)

/* Both operands known: folding at compile time against the machine. */
#define PAIR(a, b) do { \
        volatile u32 va = (a), vb = (b); \
        volatile u64 wa = (u64)(a) << 32 | (b); \
        u32 p = (a), q = (b); \
        u64 w = (u64)p << 32 | q; \
        CHECK("f+", b, a, p + q, va + vb); \
        CHECK("f*", b, a, p * q, va * vb); \
        CHECK("f>>", b, a, (int)p >> (q & 31), (int)va >> (vb & 31)); \
        CHECK("f<", b, a, (int)p < (int)q, (int)va < (int)vb); \
        CHECK("fu<", b, a, p < q, va < vb); \
        CHECK("fu/", b, a, p / (q | 1), va / (vb | 1)); \
        CHECK("fs%", b, a, (int)p % ((int)(q >> 1) | 1), (int)va % ((int)(vb >> 1) | 1)); \
        CHECK("fll*", b, a, w * w, wa * wa); \
        CHECK("fll/", b, a, w / (q | 1), wa / (vb | 1)); \
        CHECK("flls/", b, a, (s64)w / ((int)(q >> 1) | 1), (s64)wa / ((int)(vb >> 1) | 1)); \
        CHECK("fll>>", b, a, (s64)w >> (q & 63), (s64)wa >> (vb & 63)); \
        CHECK("fll-", b, a, w - ((u64)q << 32 | p), wa - ((u64)vb << 32 | va)); \
        CHECK("fs8", b, a, (signed char)(p ^ q), (signed char)(va ^ vb)); \
        CHECK("fmulh", b, a, (s64)(int)p * (int)q >> 32, (s64)(int)va * (int)vb >> 32); \
    } while (0)

static void pairs(void)
{
    PAIR(0u, 0u); PAIR(1u, 0xffffffffu); PAIR(0x80000000u, 0x7fffffffu); PAIR(0x80000000u, 0x80000000u);
    PAIR(0xffffffffu, 0xffffffffu); PAIR(0x12345678u, 0x9abcdef0u); PAIR(0xfedcba98u, 33u);
    PAIR(0x7fffffffu, 63u); PAIR(0xdeadbeefu, 31u); PAIR(0x0000ffffu, 0xffff0000u); PAIR(7u, 0xfffffff9u);
}

/* Comparisons of 64-bit values that decide branches, by sign and by half. */
static int order(s64 a, s64 b)
{
    int r = 0;
    if (a < b) r |= 1;
    if (a <= b) r |= 2;
    if (a > b) r |= 4;
    if (a >= b) r |= 8;
    if (a == b) r |= 16;
    if (a != b) r |= 32;
    if ((u64)a < (u64)b) r |= 64;
    if ((u64)a <= (u64)b) r |= 128;
    if ((u64)a > (u64)b) r |= 256;
    if ((u64)a >= (u64)b) r |= 512;
    if (a < 0) r |= 1024;
    if (a > 0) r |= 2048;
    if (!a) r |= 4096;
    if (a < 0x100000000ll) r |= 8192;
    if (a > -5) r |= 16384;
    return r;
}

static void orders(void)
{
    static const u32 h[] = { 0, 1, 0x7fffffff, 0x80000000u, 0xffffffffu };
    int i, j;
    u32 sum = 0;

    for (i = 0; i < 25; i++)
        for (j = 0; j < 25; j++) {
            u64 a = (u64)h[i / 5] << 32 | h[i % 5], b = (u64)h[j / 5] << 32 | h[j % 5];
            sum = sum * 31 + (u32)order((s64)a, (s64)b);
        }
    printf("orders %08x\n", sum);
}

static u32 rotl(u32 x, int n) { return x << n | x >> (32 - n); }
static u64 rotl64(u64 x, int n) { return n & 63 ? x << (n & 63) | x >> (64 - (n & 63)) : x; }

int main(void)
{
    int n;
    u32 r = 0x9e3779b9u;
    u64 q = 0x9e3779b97f4a7c15ull;

#define RUN(k) with_##k();
    LIST(RUN)
    pairs();
    orders();
    for (n = 1; n < 32; n++)
        r = rotl(r, n) + (u32)n;
    for (n = 0; n < 64; n++)
        q = rotl64(q, n) + (u32)n;
    printf("rotl %08x %08x%08x\n", r, (u32)(q >> 32), (u32)q);
    printf("%d differences\n", bad);
    return 0;
}
