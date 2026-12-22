/* Host test: the runtime, compiled natively under an rt_ prefix, against the
 * host's IEEE hardware and native 64-bit arithmetic, bit for bit (NaN results:
 * NaN-ness, plus the canonical pattern we document).
 * usage: host_test [random-vectors-per-operation] */
#include <stdio.h>
#include <stdlib.h>

#include "gen.h"

#define RT(name) rt_##name
#include "rt_api.h"

typedef struct {
    const char *name;
    unsigned long long vectors;
    unsigned long long bad;
} stat_t;

static stat_t stats[128];
static int nstats;
static unsigned long long total_bad;

static int stat_new(const char *name)
{
    stats[nstats].name = name;
    return nstats++;
}

static void check(int id, int ok, uint64_t a, uint64_t b, uint64_t got,
                  uint64_t want)
{
    stats[id].vectors++;
    if (ok)
        return;
    stats[id].bad++;
    total_bad++;
    if (stats[id].bad <= 5)
        printf("MISMATCH %s a=%016llx b=%016llx got=%016llx want=%016llx\n",
               stats[id].name, (unsigned long long)a, (unsigned long long)b,
               (unsigned long long)got, (unsigned long long)want);
}

#define EQ(id, a, b, got, want) \
    do { \
        uint64_t g_ = (uint64_t)(got), w_ = (uint64_t)(want); \
        check(id, g_ == w_, a, b, g_, w_); \
    } while (0)

static void fres32(int id, uint64_t a, uint64_t b, float got, float want)
{
    uint32_t g = u_of(got), w = u_of(want);
    check(id, want != want ? g == 0x7FC00000u : g == w, a, b, g, w);
}

static void fres64(int id, uint64_t a, uint64_t b, double got, double want)
{
    uint64_t g = v_of(got), w = v_of(want);
    check(id, want != want ? g == 0x7FF8000000000000ull : g == w, a, b, g, w);
}

/* ---- floating-point arithmetic and comparisons ---- */

static int id_f[2][4], id_c[2][7], id_n[2];

#define PAIR_CHECKS(W, x, y, T, FN, SFX, RES, A, B) \
    do { \
        T x = A, y = B; \
        uint64_t ua = BITS##W(x), ub = BITS##W(y); \
        int un = x != x || y != y; \
        RES(id_f[FN][0], ua, ub, rt___add##SFX##3(x, y), x + y); \
        RES(id_f[FN][1], ua, ub, rt___sub##SFX##3(x, y), x - y); \
        RES(id_f[FN][2], ua, ub, rt___mul##SFX##3(x, y), x * y); \
        RES(id_f[FN][3], ua, ub, rt___div##SFX##3(x, y), x / y); \
        CMP(0, FN, rt___eq##SFX##2(x, y), == 0, x == y); \
        CMP(1, FN, rt___ne##SFX##2(x, y), != 0, x != y); \
        CMP(2, FN, rt___lt##SFX##2(x, y), < 0, x < y); \
        CMP(3, FN, rt___le##SFX##2(x, y), <= 0, x <= y); \
        CMP(4, FN, rt___gt##SFX##2(x, y), > 0, x > y); \
        CMP(5, FN, rt___ge##SFX##2(x, y), >= 0, x >= y); \
        CMP(6, FN, rt___unord##SFX##2(x, y), != 0, un); \
        check(id_n[FN], BITS##W(rt___neg##SFX##2(x)) == BITS##W(-x), ua, 0, \
              BITS##W(rt___neg##SFX##2(x)), BITS##W(-x)); \
    } while (0)

#define BITS32 u_of
#define BITS64 v_of
#define CMP(k, FN, call, test, want) \
    do { \
        int r_ = call; \
        check(id_c[FN][k], (r_ test) == (want), ua, ub, (uint64_t)r_, \
              (uint64_t)(want)); \
    } while (0)

static void pair32(uint32_t a, uint32_t b)
{
    PAIR_CHECKS(32, x, y, float, 0, sf, fres32, f_of(a), f_of(b));
}

static void pair64(uint64_t a, uint64_t b)
{
    PAIR_CHECKS(64, x, y, double, 1, df, fres64, d_of(a), d_of(b));
}

static void test_arith(unsigned long long n)
{
    static const char *an[2][4] = {
        { "__addsf3", "__subsf3", "__mulsf3", "__divsf3" },
        { "__adddf3", "__subdf3", "__muldf3", "__divdf3" }
    };
    static const char *cn[2][7] = {
        { "__eqsf2", "__nesf2", "__ltsf2", "__lesf2", "__gtsf2", "__gesf2",
          "__unordsf2" },
        { "__eqdf2", "__nedf2", "__ltdf2", "__ledf2", "__gtdf2", "__gedf2",
          "__unorddf2" }
    };
    size_t i, j;
    unsigned long long k;
    int w, m;

    for (w = 0; w < 2; w++) {
        for (m = 0; m < 4; m++)
            id_f[w][m] = stat_new(an[w][m]);
        for (m = 0; m < 7; m++)
            id_c[w][m] = stat_new(cn[w][m]);
        id_n[w] = stat_new(w ? "__negdf2" : "__negsf2");
    }
    for (i = 0; i < NSPECIAL32; i++)
        for (j = 0; j < NSPECIAL32; j++)
            pair32(spec32(i), spec32(j));
    for (i = 0; i < NSPECIAL64; i++)
        for (j = 0; j < NSPECIAL64; j++)
            pair64(spec64(i), spec64(j));
    for (k = 0; k < n; k++) {
        uint64_t a, b;
        fp_pair(F32, &a, &b);
        pair32((uint32_t)a, (uint32_t)b);
        fp_pair(F64, &a, &b);
        pair64(a, b);
    }
}

/* ---- conversions ---- */

static int id_ext, id_trunc, id_fix[8], id_flt[8];
static const char *const fix_name[8] = {
    "__fixsfsi", "__fixunssfsi", "__fixsfdi", "__fixunssfdi",
    "__fixdfsi", "__fixunsdfsi", "__fixdfdi", "__fixunsdfdi"
};

/* Is the C conversion of x defined for this target type? */
static int defined_for(double x, int kind)
{
    switch (kind) {
    case 0: return x > -2147483649.0 && x < 2147483648.0;
    case 1: return x > -1.0 && x < 4294967296.0;
    case 2: return x >= -9223372036854775808.0 && x < 9223372036854775808.0;
    default: return x > -1.0 && x < 18446744073709551616.0;
    }
}

/* What we document where C leaves it undefined. */
static uint64_t saturated(double x, int kind)
{
    static const uint64_t max[4] = {
        0x7FFFFFFF, 0xFFFFFFFF, 0x7FFFFFFFFFFFFFFF, 0xFFFFFFFFFFFFFFFF
    };
    static const uint64_t min[4] = {
        0xFFFFFFFF80000000, 0, 0x8000000000000000, 0
    };
    return x != x || x > 0 ? max[kind] : min[kind];
}

#define SEXT(v) ((uint64_t)(int64_t)(v))

/* single: the operand is the float f (x is the same value); else the double x */
static void fix_checks(int single, float f, double x, uint64_t bits)
{
    int base = single ? 0 : 4;
    uint64_t got[4], want;
    int k;

    got[0] = SEXT(single ? rt___fixsfsi(f) : rt___fixdfsi(x));
    got[1] = single ? rt___fixunssfsi(f) : rt___fixunsdfsi(x);
    got[2] = SEXT(single ? rt___fixsfdi(f) : rt___fixdfdi(x));
    got[3] = single ? rt___fixunssfdi(f) : rt___fixunsdfdi(x);
    for (k = 0; k < 4; k++) {
        if (!defined_for(x, k))
            want = saturated(x, k);
        else if (k == 0)
            want = SEXT(single ? (int32_t)f : (int32_t)x);
        else if (k == 1)
            want = single ? (uint32_t)f : (uint32_t)x;
        else if (k == 2)
            want = SEXT(single ? (int64_t)f : (int64_t)x);
        else
            want = single ? (uint64_t)f : (uint64_t)x;
        /* only vectors with a defined C result are counted per operation */
        if (defined_for(x, k))
            EQ(id_fix[base + k], bits, 0, got[k], want);
        else if (got[k] != want)
            check(id_fix[base + k], 0, bits, 0, got[k], want);
    }
}

static void conv32(uint32_t a)
{
    float f = f_of(a);
    fres64(id_ext, a, 0, rt___extendsfdf2(f), (double)f);
    fix_checks(1, f, (double)f, a);
}

static void conv64(uint64_t a)
{
    double x = d_of(a);
    fres32(id_trunc, a, 0, rt___truncdfsf2(x), (float)x);
    fix_checks(0, 0.0f, x, a);
}

static void conv_int(uint64_t v)
{
    int32_t s = (int32_t)(uint32_t)v;
    uint32_t u = (uint32_t)v;
    int64_t l = (int64_t)v;

    fres32(id_flt[0], v, 0, rt___floatsisf(s), (float)s);
    fres32(id_flt[1], v, 0, rt___floatunsisf(u), (float)u);
    fres32(id_flt[2], v, 0, rt___floatdisf(l), (float)l);
    fres32(id_flt[3], v, 0, rt___floatundisf(v), (float)v);
    fres64(id_flt[4], v, 0, rt___floatsidf(s), (double)s);
    fres64(id_flt[5], v, 0, rt___floatunsidf(u), (double)u);
    fres64(id_flt[6], v, 0, rt___floatdidf(l), (double)l);
    fres64(id_flt[7], v, 0, rt___floatundidf(v), (double)v);
}

static int all_fix_reached(unsigned long long n)
{
    int k;
    for (k = 0; k < 8; k++)
        if (stats[id_fix[k]].vectors < n)
            return 0;
    return 1;
}

static void test_conv(unsigned long long n)
{
    static const char *const flt_name[8] = {
        "__floatsisf", "__floatunsisf", "__floatdisf", "__floatundisf",
        "__floatsidf", "__floatunsidf", "__floatdidf", "__floatundidf"
    };
    size_t i;
    unsigned long long k;
    int d;

    id_ext = stat_new("__extendsfdf2");
    id_trunc = stat_new("__truncdfsf2");
    for (d = 0; d < 8; d++)
        id_fix[d] = stat_new(fix_name[d]);
    for (d = 0; d < 8; d++)
        id_flt[d] = stat_new(flt_name[d]);

    for (i = 0; i < NSPECIAL32; i++)
        for (d = -2; d <= 2; d++)
            conv32(spec32(i) + (uint32_t)d);
    for (i = 0; i < NSPECIAL64; i++)
        for (d = -2; d <= 2; d++)
            conv64(spec64(i) + (uint64_t)(int64_t)d);
    for (i = 0; i < COUNT(special_int); i++)
        for (d = -2; d <= 2; d++)
            conv_int(special_int[i] + (uint64_t)(int64_t)d);
    for (k = 0; k < n; k++) {
        conv32((uint32_t)fp_one(F32));
        conv64(fp_one(F64));
        conv_int(int_one());
    }
    /* out-of-range draws do not count: top up until every fix* has n */
    while (!all_fix_reached(n)) {
        uint64_t v = int_one();
        float f = (float)(uint32_t)v;
        conv32(u_of(rnd() & 1 ? f : (float)(v >> 1)));
        conv64(v_of(rnd() & 1 ? (double)(uint32_t)v : (double)(v >> 1)));
        conv32(u_of((float)rnd_in(0, 1000000) / 64.0f));
        conv64(v_of((double)rnd_in(0, 1000000) / 64.0));
    }
}

/* ---- integers ---- */

enum {
    I_MULDI, I_DIVDI, I_MODDI, I_DIVMODDI, I_UDIVDI, I_UMODDI, I_UDIVMODDI,
    I_ASHL, I_ASHR, I_LSHR, I_CMP, I_UCMP, I_NEG,
    I_CLZSI, I_CTZSI, I_CLZDI, I_CTZDI, I_POPSI, I_POPDI, I_PARSI, I_FFSSI,
    I_FFSDI, I_BSWAPSI, I_BSWAPDI,
    I_MULSI, I_DIVSI, I_UDIVSI, I_MODSI, I_UMODSI, I_N
};

static const char *const int_name[I_N] = {
    "__muldi3", "__divdi3", "__moddi3", "__divmoddi4", "__udivdi3",
    "__umoddi3", "__udivmoddi4", "__ashldi3", "__ashrdi3", "__lshrdi3",
    "__cmpdi2", "__ucmpdi2", "__negdi2", "__clzsi2", "__ctzsi2", "__clzdi2",
    "__ctzdi2", "__popcountsi2", "__popcountdi2", "__paritysi2", "__ffssi2",
    "__ffsdi2", "__bswapsi2", "__bswapdi2", "__mulsi3", "__divsi3",
    "__udivsi3", "__modsi3", "__umodsi3"
};

static int id_i[I_N];

static int clz_ref(uint64_t x, int w)
{
    int n = 0, i;
    for (i = w - 1; i >= 0 && !((x >> i) & 1); i--)
        n++;
    return n;
}

static int ctz_ref(uint64_t x, int w)
{
    int i = 0;
    while (i < w && !((x >> i) & 1))
        i++;
    return i;
}

static int pop_ref(uint64_t x)
{
    int n = 0;
    for (; x; x >>= 1)
        n += (int)(x & 1);
    return n;
}

static uint64_t swap_ref(uint64_t x, int bytes)
{
    uint64_t r = 0;
    int i;
    for (i = 0; i < bytes; i++)
        r = (r << 8) | ((x >> (8 * i)) & 0xFF);
    return r;
}

#define Q(x) ((unsigned long long)(x))
#define SQ(x) ((long long)(x))
#define ID(k) id_i[k]

static void int_checks(uint64_t a, uint64_t b)
{
    int64_t sa = (int64_t)a, sb = (int64_t)b;
    uint32_t x = (uint32_t)a, y = (uint32_t)b;
    int sh = (int)(b & 63);
    unsigned long long urem = 0;
    long long srem = 0;

    EQ(ID(I_MULDI), a, b, rt___muldi3(SQ(a), SQ(b)), a * b);
    if (b != 0) {
        uint64_t q = rt___udivmoddi4(a, b, &urem);
        EQ(ID(I_UDIVDI), a, b, rt___udivdi3(a, b), a / b);
        EQ(ID(I_UMODDI), a, b, rt___umoddi3(a, b), a % b);
        check(ID(I_UDIVMODDI), q == a / b && urem == a % b
              && rt___udivmoddi4(a, b, 0) == q, a, b, q, a / b);
        if (!(sa == INT64_MIN && sb == -1)) {
            long long sq = rt___divmoddi4(sa, sb, &srem);
            EQ(ID(I_DIVDI), a, b, rt___divdi3(sa, sb), sa / sb);
            EQ(ID(I_MODDI), a, b, rt___moddi3(sa, sb), sa % sb);
            check(ID(I_DIVMODDI), sq == sa / sb && srem == sa % sb, a, b,
                  (uint64_t)sq, (uint64_t)(sa / sb));
        }
    }
    EQ(ID(I_ASHL), a, b, rt___ashldi3(sa, sh), a << sh);
    EQ(ID(I_LSHR), a, b, rt___lshrdi3(sa, sh), a >> sh);
    EQ(ID(I_ASHR), a, b, rt___ashrdi3(sa, sh), sa >> sh);
    EQ(ID(I_CMP), a, b, rt___cmpdi2(sa, sb), sa < sb ? 0 : sa == sb ? 1 : 2);
    EQ(ID(I_UCMP), a, b, rt___ucmpdi2(a, b), a < b ? 0 : a == b ? 1 : 2);
    EQ(ID(I_NEG), a, 0, rt___negdi2(sa), 0 - a);

    if (x) { /* clz(0) and ctz(0) are undefined in GCC's interface */
        EQ(ID(I_CLZSI), x, 0, rt___clzsi2(x), clz_ref(x, 32));
        EQ(ID(I_CTZSI), x, 0, rt___ctzsi2(x), ctz_ref(x, 32));
    }
    if (a) {
        EQ(ID(I_CLZDI), a, 0, rt___clzdi2(a), clz_ref(a, 64));
        EQ(ID(I_CTZDI), a, 0, rt___ctzdi2(a), ctz_ref(a, 64));
    }
    EQ(ID(I_POPSI), x, 0, rt___popcountsi2(x), pop_ref(x));
    EQ(ID(I_POPDI), a, 0, rt___popcountdi2(a), pop_ref(a));
    EQ(ID(I_PARSI), x, 0, rt___paritysi2(x), pop_ref(x) & 1);
    EQ(ID(I_FFSSI), x, 0, rt___ffssi2(x), x ? ctz_ref(x, 32) + 1 : 0);
    EQ(ID(I_FFSDI), a, 0, rt___ffsdi2(a), a ? ctz_ref(a, 64) + 1 : 0);
    EQ(ID(I_BSWAPSI), x, 0, rt___bswapsi2(x), swap_ref(x, 4));
    EQ(ID(I_BSWAPDI), a, 0, rt___bswapdi2(a), swap_ref(a, 8));

    EQ(ID(I_MULSI), x, y, rt___mulsi3(x, y), (uint32_t)(x * y));
    if (y) {
        EQ(ID(I_UDIVSI), x, y, rt___udivsi3(x, y), x / y);
        EQ(ID(I_UMODSI), x, y, rt___umodsi3(x, y), x % y);
        if (!((int32_t)x == INT32_MIN && (int32_t)y == -1)) {
            EQ(ID(I_DIVSI), x, y, rt___divsi3((int32_t)x, (int32_t)y),
               (int32_t)x / (int32_t)y);
            EQ(ID(I_MODSI), x, y, rt___modsi3((int32_t)x, (int32_t)y),
               (int32_t)x % (int32_t)y);
        }
    }
}

/* Behaviour we document for operands C leaves undefined. */
static void test_int_documented(void)
{
    int id = stat_new("documented-edge-cases");
    unsigned long long r = 0;
    long long sr = 0;

    EQ(id, 5, 0, rt___udivmoddi4(5, 0, &r), ~0ull);
    EQ(id, 5, 0, r, 5);
    EQ(id, 0, 0, rt___divmoddi4(INT64_MIN, -1, &sr), INT64_MIN);
    EQ(id, 0, 0, sr, 0);
    EQ(id, 0, 0, rt___clzsi2(0), 32);
    EQ(id, 0, 0, rt___ctzsi2(0), 32);
    EQ(id, 0, 0, rt___clzdi2(0), 64);
    EQ(id, 0, 0, rt___ctzdi2(0), 64);
}

static void test_int(unsigned long long n)
{
    size_t i, j;
    unsigned long long k;
    int m, d, e;

    for (m = 0; m < I_N; m++)
        id_i[m] = stat_new(int_name[m]);
    for (i = 0; i < COUNT(special_int); i++)
        for (j = 0; j < COUNT(special_int); j++)
            for (d = -1; d <= 1; d++)
                for (e = -1; e <= 1; e++)
                    int_checks(special_int[i] + (uint64_t)(int64_t)d,
                               special_int[j] + (uint64_t)(int64_t)e);
    for (k = 0; k < n; k++) {
        uint64_t a = int_one(), b = int_one();
        switch (rnd() % 6) {
        case 0: /* dividend close to a multiple of the divisor */
            b >>= rnd() % 64;
            a = b * (int_one() >> (rnd() % 64)) + (uint64_t)(int64_t)rnd_in(-2, 2);
            break;
        case 1: /* close operands */
            b = a + (uint64_t)(int64_t)rnd_in(-3, 3);
            break;
        case 2: /* every divisor width */
            b >>= rnd() % 64;
            break;
        default:
            break;
        }
        int_checks(a, b);
    }
    /* draws with a zero divisor do not count: top up */
    while (stats[id_i[I_DIVSI]].vectors < n || stats[id_i[I_DIVDI]].vectors < n
           || stats[id_i[I_CLZSI]].vectors < n)
        int_checks(rnd(), rnd() >> (rnd() % 32));
}

int main(int argc, char **argv)
{
    unsigned long long n = argc > 1 ? strtoull(argv[1], 0, 10) : 100000;
    unsigned long long least = ~0ull;
    int i;

    test_int(n);
    test_int_documented();
    test_arith(n);
    test_conv(n);

    printf("%-24s %12s %10s\n", "operation", "vectors", "mismatches");
    for (i = 0; i < nstats; i++) {
        printf("%-24s %12llu %10llu\n", stats[i].name, stats[i].vectors,
               stats[i].bad);
        if (stats[i].vectors < least
            && strcmp(stats[i].name, "documented-edge-cases") != 0)
            least = stats[i].vectors;
    }
    printf("host_test: %d operations, at least %llu vectors each "
           "(%llu random requested), %llu mismatches\n",
           nstats - 1, least, n, total_bad);
    return total_bad != 0;
}
