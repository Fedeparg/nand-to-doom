/* The host libm judges ours. Same sources, every symbol prefixed n2d_.
 * usage: host_test N [samples-file [samples-per-function]]
 * Prints the accuracy tables (markdown) on stdout; exit status 1 if an exact
 * function mismatches, a special case is wrong or an error bound is broken.
 * "distance" is the number of doubles between our result and the host's,
 * which is itself not correctly rounded: test/adjudicate.py measures the true
 * error of the sampled cases written to samples-file. */
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N2D_M(name) n2d_##name
#include "n2d_math.h"

typedef unsigned long long u64;
typedef unsigned int u32;

static int failures;

static u64 state = 0x9E3779B97F4A7C15ULL;

static u64 rnd(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

static double unit(void) { return (double)(rnd() >> 11) * (1.0 / 9007199254740992.0); }
static double uni(double a, double b) { return a + (b - a) * unit(); }
static int irange(int a, int b) { return a + (int)(rnd() % (u64)(b - a + 1)); }

/* random patterns: NaNs are made quiet, we do not support signaling ones */
static double from_bits(u64 u)
{
    double d;

    if ((u & 0x7FFFFFFFFFFFFFFFULL) > 0x7FF0000000000000ULL)
        u |= 0x0008000000000000ULL;
    memcpy(&d, &u, 8);
    return d;
}
static u64 to_bits(double d) { u64 u; memcpy(&u, &d, 8); return u; }
static float from_bitsf(u32 u)
{
    float d;

    if ((u & 0x7FFFFFFFu) > 0x7F800000u)
        u |= 0x00400000u;
    memcpy(&d, &u, 4);
    return d;
}

static double sgn(void) { return rnd() & 1 ? -1.0 : 1.0; }
/* magnitude with a uniformly chosen exponent */
static double logu(int emin, int emax) { return ldexp(1.0 + unit(), irange(emin, emax)); }
/* a few ulps around p */
static double ulps(double p)
{
    return from_bits(to_bits(p) + (u64)(long long)irange(-40, 40));
}
static double close_to(double p)
{
    if (rnd() & 1)
        return ulps(p);
    return p + sgn() * logu(-52, -2);
}

enum dom {
    DOM_ROUND, DOM_POS, DOM_WIDE, DOM_EXP, DOM_EXP2, DOM_EXPM1, DOM_LOG,
    DOM_LOG1P, DOM_TRIG, DOM_UNIT, DOM_HYP, DOM_ACOSH,
    PAIR_MOD, PAIR_NEAR, PAIR_POW
};

static double gen1(enum dom d)
{
    int c = (int)(rnd() % 16);

    if (c == 0)
        return from_bits(rnd()); /* any pattern: NaN, huge, subnormal */
    if (c == 1)
        return sgn() * from_bits(rnd() >> 12); /* subnormals */
    switch (d) {
    case DOM_ROUND:
        if (c < 6)
            return (double)irange(-200000, 200000) * 0.5 + (c == 2 ? 0 : sgn() * logu(-50, -30));
        if (c < 10)
            return ulps(sgn() * (floor(logu(0, 62)) + 0.5 * (double)irange(0, 1)));
        return sgn() * logu(-10, 70);
    case DOM_POS:
        if (c < 8) {
            double r = floor(logu(1, 26)); /* around perfect squares */
            return ulps(r * r);
        }
        return logu(-1022, 1023);
    case DOM_WIDE:
        if (c < 5)
            return sgn() * logu(-1070, 1023);
        if (c < 9)
            return uni(-4.0, 4.0);
        if (c < 11)
            return close_to(sgn() * (double)irange(1, 8) / 8.0);
        return sgn() * logu(-30, 70);
    case DOM_EXP:
        if (c < 7)
            return uni(-745.2, 709.8);
        if (c < 9)
            return uni(-1.0, 1.0);
        if (c < 11)
            return sgn() * logu(-60, 2);
        if (c == 11)
            return uni(-745.2, -707.0); /* subnormal results */
        if (c == 12)
            return close_to(709.782712893384);
        return (double)irange(-70000, 70000) * (log(2.0) / 128.0);
    case DOM_EXP2:
        if (c < 7)
            return uni(-1075.0, 1024.0);
        if (c < 9)
            return uni(-1.0, 1.0);
        if (c < 11)
            return sgn() * logu(-60, 3);
        if (c == 11)
            return uni(-1075.0, -1021.0);
        return close_to((double)irange(-1074, 1023) / (c == 12 ? 1 : 128));
    case DOM_EXPM1:
        if (c < 5)
            return uni(-40.0, 40.0);
        if (c < 8)
            return uni(-1.0, 1.0);
        if (c < 10)
            return close_to(sgn() * (c == 8 ? 0.25 : 0.0));
        if (c < 13)
            return sgn() * logu(-60, 1);
        if (c == 13)
            return uni(0.0, 709.8);
        return sgn() * uni(0.2, 2.0);
    case DOM_LOG:
        if (c < 6)
            return logu(-1074, 1023);
        if (c < 9)
            return close_to(1.0);
        if (c < 12)
            return uni(0.5, 2.0);
        if (c == 12)
            return pow(10.0, (double)irange(-300, 300));
        return uni(0.0, 100.0);
    case DOM_LOG1P:
        if (c < 5)
            return sgn() * logu(-60, -1);
        if (c < 8)
            return uni(-0.999, 3.0);
        if (c < 10)
            return close_to(-1.0);
        if (c < 12)
            return logu(-1, 1023);
        return uni(-0.3, 0.45);
    case DOM_TRIG:
        if (c < 4)
            return uni(-10.0, 10.0);
        if (c < 8)
            return sgn() * logu(-30, 1023);
        if (c < 11) /* next to multiples of pi/2: the reduction cancels */
            return ulps(sgn() * floor(logu(0, 30)) * 1.5707963267948966);
        if (c < 13)
            return ulps(sgn() * (double)irange(1, 64) * 0.7853981633974483);
        return sgn() * logu(-1, 60);
    case DOM_UNIT:
        if (c < 7)
            return uni(-1.0, 1.0);
        if (c < 10)
            return sgn() * (1.0 - logu(-53, -2));
        if (c < 13)
            return sgn() * logu(-40, -2);
        return close_to(sgn() * 0.5);
    case DOM_HYP:
        if (c < 5)
            return uni(-30.0, 30.0);
        if (c < 8)
            return uni(-2.0, 2.0);
        if (c < 10)
            return sgn() * logu(-40, 2);
        if (c < 12)
            return sgn() * uni(0.0, 711.0);
        if (c == 12)
            return sgn() * close_to(710.4758600739439);
        return sgn() * close_to(1.0);
    case DOM_ACOSH:
        if (c < 6)
            return 1.0 + logu(-52, 5);
        if (c < 9)
            return uni(1.0, 10.0);
        if (c < 12)
            return logu(0, 1023);
        return close_to(0x1p28);
    default:
        return from_bits(rnd());
    }
}

static void gen2(enum dom d, double *x, double *y)
{
    int c = (int)(rnd() % 16), e;

    if (c == 0) {
        *x = from_bits(rnd());
        *y = from_bits(rnd());
        return;
    }
    if (c == 1) { /* both subnormal or close to it */
        *x = sgn() * from_bits(rnd() >> irange(10, 40));
        *y = sgn() * from_bits(rnd() >> irange(10, 40));
        return;
    }
    switch (d) {
    case PAIR_MOD:
        e = irange(-1060, 1000);
        if (c < 5) {
            *y = sgn() * ldexp(1.0 + unit(), e);
            *x = sgn() * ldexp(1.0 + unit(), e + irange(-2, 12));
        } else if (c < 8) { /* quotients near n + 1/2 */
            *y = (double)irange(1, 1000000) * (c == 5 ? 1.0 : 0x1p-7);
            *x = sgn() * *y * ((double)irange(0, 100000) + 0.5);
            if (c == 7)
                *x = ulps(*x);
        } else if (c < 11) {
            *x = sgn() * logu(-1074, 1023);
            *y = sgn() * logu(-1074, 1023);
        } else {
            *x = sgn() * uni(0.0, 1000.0);
            *y = sgn() * uni(0.01, 10.0);
        }
        return;
    case PAIR_POW:
        if (c < 7) { /* result anywhere in the finite range */
            *x = c < 4 ? logu(-1070, 1023) : uni(0.001, 10.0);
            *y = uni(-745.0, 709.0) / log(*x);
        } else if (c < 9) { /* x near 1, large y */
            *x = close_to(1.0);
            *y = uni(-745.0, 709.0) / log(*x);
        } else if (c < 11) { /* negative base, integer exponent */
            *x = -uni(0.1, 20.0);
            *y = (double)irange(-200, 200);
        } else if (c < 13) {
            *x = (double)irange(1, 100);
            *y = (double)irange(-30, 60) / (c == 11 ? 1.0 : 4.0);
        } else {
            *x = uni(0.0, 4.0);
            *y = sgn() * logu(-70, 8);
        }
        return;
    default: /* PAIR_NEAR */
        e = irange(-1070, 1018);
        if (c < 6) {
            *x = sgn() * ldexp(1.0 + unit(), e);
            *y = sgn() * ldexp(1.0 + unit(), e + irange(-4, 4));
        } else if (c < 9) {
            *x = sgn() * uni(0.0, 100.0);
            *y = sgn() * uni(0.0, 100.0);
        } else if (c < 11) {
            *x = sgn() * logu(-1074, 1023);
            *y = sgn() * logu(-1074, 1023);
        } else if (c < 13) {
            *x = sgn() * logu(-20, 20);
            *y = rnd() & 1 ? ulps(*x) : *x * sgn();
        } else {
            *x = sgn() * ldexp(1.0 + unit(), e);
            *y = sgn() * ldexp(1.0 + unit(), e + irange(-70, 70));
        }
        return;
    }
}

/* number of representable doubles between a and b; NaNs match only NaNs */
static u64 dist(double a, double b)
{
    u64 x = to_bits(a), y = to_bits(b);

    if (isnan(a) || isnan(b))
        return isnan(a) && isnan(b) ? 0 : ~0ULL;
    x = x >> 63 ? 0x8000000000000000ULL - (x & ~0x8000000000000000ULL) : 0x8000000000000000ULL + x;
    y = y >> 63 ? 0x8000000000000000ULL - (y & ~0x8000000000000000ULL) : 0x8000000000000000ULL + y;
    if (x == y) /* -0 against +0 counts as wrong */
        return (to_bits(a) >> 63) != (to_bits(b) >> 63) ? ~0ULL : 0;
    return x > y ? x - y : y - x;
}

/* error of a float result in float ulps of a (much more precise) reference */
static double errf(float got, double ref)
{
    int e;
    double u;

    if (isnan(ref) || isnan(got))
        return isnan(ref) && isnan(got) ? 0.0 : HUGE_VAL;
    if (isinf(got) || isinf(ref)) {
        if (got == (float)ref)
            return 0.0;
        if (isinf(ref))
            return HUGE_VAL;
        ref = fabs(ref);
        return (0x1p128 - ref) / 0x1p104;
    }
    if (ref == 0.0)
        return got == 0.0f && !signbit(got) == !signbit(ref) ? 0.0 : HUGE_VAL;
    (void)frexp(ref, &e);
    u = ldexp(1.0, (e - 1 < -126 ? -126 : e - 1) - 23);
    return fabs((double)got - ref) / u;
}

/* ---- samples for the exact judge ---- */

#define KEEP 10000

static long keep_max = 500; /* per function and kind, argv[3] */

struct sample { double x, y, got; };

static FILE *samples;

struct sampler {
    struct sample differ[KEEP], random[KEEP];
    long ndiffer, nrandom;
};

static void keep(struct sample *s, long *n, double x, double y, double got)
{
    long i = *n < keep_max ? *n : (long)(rnd() % (u64)(*n + 1));

    ++*n;
    if (i < keep_max) {
        s[i].x = x;
        s[i].y = y;
        s[i].got = got;
    }
}

static void write_samples(const char *name, const struct sampler *s)
{
    long i;

    if (!samples)
        return;
    for (i = 0; i < keep_max && i < s->ndiffer; i++)
        fprintf(samples, "%s %a %a %a\n", name, s->differ[i].x, s->differ[i].y, s->differ[i].got);
    for (i = 0; i < keep_max && i < s->nrandom; i++)
        fprintf(samples, "%s %a %a %a\n", name, s->random[i].x, s->random[i].y, s->random[i].got);
}

struct stat {
    long n, h[4];
    u64 max;
    double wx, wy, wgot, wref;
};

static void account(struct stat *st, struct sampler *sm, double x, double y,
                    double got, double ref)
{
    u64 d = dist(got, ref);

    st->n++;
    st->h[d > 2 ? 3 : d]++;
    if (d > st->max) {
        st->max = d;
        st->wx = x;
        st->wy = y;
        st->wgot = got;
        st->wref = ref;
    }
    if (!isfinite(got) || got == 0.0)
        return;
    if (d)
        keep(sm->differ, &sm->ndiffer, x, y, got);
    if (st->n % 64 == 0)
        keep(sm->random, &sm->nrandom, x, y, got);
}

static void report(const char *name, int exact, const struct stat *st)
{
    int bad = exact ? st->max != 0 : st->max > 3;

    printf("| %s | %ld | %ld | %ld | %ld | %ld |", name, st->n, st->h[0], st->h[1], st->h[2], st->h[3]);
    if (st->max == ~0ULL)
        printf(" wrong |");
    else
        printf(" %llu |", st->max);
    if (st->max)
        printf(" `%a`, `%a` |\n", st->wx, st->wy);
    else
        printf(" |\n");
    /* the exact judge always sees the case farthest from the host */
    if (!exact && samples && st->max)
        fprintf(samples, "%s %a %a %a\n", name, st->wx, st->wy, st->wgot);
    if (bad) {
        failures++;
        fprintf(stderr, "FAIL %s(%a, %a) = %a, host %a\n", name, st->wx, st->wy, st->wgot, st->wref);
    }
}

typedef double (*fn1)(double);
typedef double (*fn2)(double, double);
typedef float (*fn1f)(float);
typedef float (*fn2f)(float, float);

static void run1(const char *name, fn1 ours, fn1 host, int exact, enum dom d, long n)
{
    static struct sampler sm;
    struct stat st;
    long i;

    memset(&st, 0, sizeof st);
    sm.ndiffer = sm.nrandom = 0;
    for (i = 0; i < n; i++) {
        double x = gen1(d);
        account(&st, &sm, x, 0.0, ours(x), host(x));
    }
    report(name, exact, &st);
    if (!exact)
        write_samples(name, &sm);
}

static void run2(const char *name, fn2 ours, fn2 host, int exact, enum dom d, long n)
{
    static struct sampler sm;
    struct stat st;
    long i;

    memset(&st, 0, sizeof st);
    sm.ndiffer = sm.nrandom = 0;
    for (i = 0; i < n; i++) {
        double x, y, a, b;
        gen2(d, &x, &y);
        /* C leaves fmin/fmax of zeros of opposite sign open */
        if (x == 0.0 && y == 0.0 && (name[0] == 'f' && name[1] == 'm' && name[2] != 'o'))
            continue;
        a = ours(x, y);
        b = host(x, y);
        account(&st, &sm, x, y, a, b);
    }
    report(name, exact, &st);
    if (!exact)
        write_samples(name, &sm);
}

struct fstat { long n, h[4]; double max; float wx, wy, wgot; double wref; };

static void accountf(struct fstat *st, float x, float y, float got, double ref)
{
    double e = errf(got, ref);

    st->n++;
    st->h[e <= 0.5 ? 0 : e <= 0.501 ? 1 : e <= 1.0 ? 2 : 3]++;
    if (e > st->max) {
        st->max = e;
        st->wx = x;
        st->wy = y;
        st->wgot = got;
        st->wref = ref;
    }
}

static void reportf(const char *name, int exact, const struct fstat *st)
{
    int bad = exact ? st->max > 0.5 : st->max > 0.501;

    printf("| %sf | %ld | %ld | %ld | %ld | %ld | %.6f |", name, st->n, st->h[0], st->h[1], st->h[2], st->h[3], st->max);
    if (st->max > 0.5)
        printf(" `%a`, `%a` |\n", (double)st->wx, (double)st->wy);
    else
        printf(" |\n");
    if (bad) {
        failures++;
        fprintf(stderr, "FAIL %sf(%a, %a) = %a, reference %a\n", name,
                (double)st->wx, (double)st->wy, (double)st->wgot, st->wref);
    }
}

static float argf(double x)
{
    return rnd() % 4 == 0 ? from_bitsf((u32)rnd()) : (float)x;
}

/* The float variants: the host double function is the reference. */
static void run1f(const char *name, fn1f ours, fn1 host, int exact, enum dom d, long n)
{
    struct fstat st;
    long i;

    memset(&st, 0, sizeof st);
    for (i = 0; i < n; i++) {
        float x = argf(gen1(d));
        double ref = host((double)x);
        float got = ours(x);
        if (strcmp(name, "logb") == 0 && x != 0.0f && isfinite(x))
            ref = (double)logbf(x);
        accountf(&st, x, 0.0f, got, ref);
    }
    reportf(name, exact, &st);
}

static void run2f(const char *name, fn2f ours, fn2 host, fn2f hostf, int exact, enum dom d, long n)
{
    struct fstat st;
    long i;

    memset(&st, 0, sizeof st);
    for (i = 0; i < n; i++) {
        double dx, dy;
        float x, y, got;
        double ref;
        gen2(d, &dx, &dy);
        x = argf(dx);
        y = argf(dy);
        if (x == 0.0f && y == 0.0f && (name[0] == 'f' && name[1] == 'm' && name[2] != 'o'))
            continue;
        got = ours(x, y);
        /* exact functions whose result depends on the float format */
        ref = exact ? (double)hostf(x, y) : host((double)x, (double)y);
        accountf(&st, x, y, got, ref);
    }
    reportf(name, exact, &st);
}

/* ---- special cases ---- */

static const double special[] = {
    0.0, -0.0, 1.0, -1.0, 0.5, -0.5, 2.0, -2.0, 3.0, -3.0, 1.5, -1.5, 2.5, -2.5,
    4.0, -4.0, HUGE_VAL, -HUGE_VAL, 0.0 / 0.0, 0x1p-1074, -0x1p-1074, DBL_MIN,
    -DBL_MIN, DBL_MAX, -DBL_MAX, 1e300, -1e300, 1e-300, -1e-300,
    3.141592653589793, -3.141592653589793, 1.5707963267948966, 0x1p52, -0x1p52,
    0x1p53, 0x1.fffffffffffffp52, -0x1.fffffffffffffp52, 1023.0, 1024.0,
    -1074.0, -1075.0, 709.782712893384, 709.7827128933841, -745.1332191019411,
    -745.1332191019412, 710.475860073944, 0x1.0000000000001p0,
    0x1.fffffffffffffp-1, -0x1.fffffffffffffp-1, 0x1p31, -0x1p31, 1e10, 1e22
};
#define NSPECIAL (sizeof special / sizeof special[0])

static void special_check(const char *name, int exact, double x, double y, double got, double ref)
{
    u64 d = dist(got, ref);

    if (d > (exact ? 0u : 1u)) {
        failures++;
        fprintf(stderr, "FAIL special %s(%a, %a) = %a, host %a\n", name, x, y, got, ref);
    }
}

static void specials(void)
{
    size_t i, j;

    for (i = 0; i < NSPECIAL; i++) {
        double x = special[i];
#define D1(name, exact, dom) special_check(#name, exact, x, 0, n2d_##name(x), name(x));
#define D2(name, exact, dom) \
        for (j = 0; j < NSPECIAL; j++) { \
            double y = special[j]; \
            if (!(x == 0 && y == 0 && (n2d_##name == n2d_fmin || n2d_##name == n2d_fmax))) \
                special_check(#name, exact, x, y, n2d_##name(x, y), name(x, y)); \
        }
#include "funcs.def"
#undef D1
#undef D2
    }
}

/* ---- the functions with other signatures ---- */

static long bad_other;

static void expect(int ok, const char *what, double x, double y)
{
    if (!ok && bad_other++ < 20)
        fprintf(stderr, "FAIL %s(%a, %a)\n", what, x, y);
}

static void one_other(double x, double y)
{
    int e1, e2, q1, q2, k = (int)(rnd() % 4200) - 2100;
    double i1, i2, a, b;
    float fx = (float)x, fy = (float)y, f1, f2;

    a = n2d_frexp(x, &e1);
    b = frexp(x, &e2);
    expect(dist(a, b) == 0 && (!isfinite(x) || e1 == e2), "frexp", x, 0);
    a = n2d_modf(x, &i1);
    b = modf(x, &i2);
    expect(dist(a, b) == 0 && dist(i1, i2) == 0, "modf", x, 0);
    expect(dist(n2d_scalbn(x, k), scalbn(x, k)) == 0, "scalbn", x, k);
    expect(dist(n2d_ldexp(x, k), ldexp(x, k)) == 0, "ldexp", x, k);
    expect(dist(n2d_scalbln(x, k * 100000L), scalbln(x, k * 100000L)) == 0, "scalbln", x, k);
    if (x != 0 && isfinite(x))
        expect(n2d_ilogb(x) == ilogb(x), "ilogb", x, 0);
    else
        /* our FP_ILOGB0 and FP_ILOGBNAN, not the host's */
        expect(n2d_ilogb(x) == (x == 0 ? INT_MIN : INT_MAX), "ilogb", x, 0);
    a = n2d_remquo(x, y, &q1);
    b = remquo(x, y, &q2);
    expect(dist(a, b) == 0 && (isnan(a) || ((q1 - q2) % 8 == 0 && (long long)q1 * q2 >= 0)),
           "remquo", x, y);
    /* out-of-range conversions are unspecified in C: we saturate like librt */
    if (fabs(x) < 0x1p62) {
        expect(n2d_lround(x) == lround(x), "lround", x, 0);
        expect(n2d_lrint(x) == lrint(x), "lrint", x, 0);
        expect(n2d_llround(x) == llround(x), "llround", x, 0);
        expect(n2d_llrint(x) == llrint(x), "llrint", x, 0);
    } else {
        long long top = x < 0 ? LLONG_MIN : LLONG_MAX; /* NaN: maximum */
        if (isnan(x))
            top = LLONG_MAX;
        if (!(fabs(x) < 0x1p63))
            expect(n2d_llrint(x) == top && n2d_llround(x) == top, "llrint sat", x, 0);
    }
    expect(n2d___fpclassify(x) == fpclassify(x), "fpclassify", x, 0);
    expect(!n2d___signbit(x) == !signbit(x), "signbit", x, 0);
    expect(n2d___isnan(x) == !!isnan(x), "isnan", x, 0);
    expect(n2d___isinf(x) == !!isinf(x), "isinf", x, 0);
    expect(n2d___isfinite(x) == !!isfinite(x), "isfinite", x, 0);

    expect(n2d___fpclassifyf(fx) == fpclassify(fx), "fpclassifyf", fx, 0);
    expect(!n2d___signbitf(fx) == !signbit(fx), "signbitf", fx, 0);
    expect(n2d___isnanf(fx) == !!isnan(fx), "isnanf", fx, 0);
    expect(n2d___isinff(fx) == !!isinf(fx), "isinff", fx, 0);
    expect(n2d___isfinitef(fx) == !!isfinite(fx), "isfinitef", fx, 0);
    f1 = n2d_frexpf(fx, &e1);
    f2 = frexpf(fx, &e2);
    expect(errf(f1, f2) == 0 && (!isfinite(fx) || e1 == e2), "frexpf", fx, 0);
    {
        float g1, g2;
        f1 = n2d_modff(fx, &g1);
        f2 = modff(fx, &g2);
        expect(errf(f1, f2) == 0 && errf(g1, g2) == 0, "modff", fx, 0);
    }
    expect(errf(n2d_scalbnf(fx, k / 8), scalbnf(fx, k / 8)) == 0, "scalbnf", fx, k / 8);
    expect(errf(n2d_ldexpf(fx, k / 8), ldexpf(fx, k / 8)) == 0, "ldexpf", fx, k / 8);
    expect(errf(n2d_scalblnf(fx, k / 8), scalblnf(fx, k / 8)) == 0, "scalblnf", fx, k / 8);
    if (fx != 0 && isfinite(fx))
        expect(n2d_ilogbf(fx) == ilogbf(fx), "ilogbf", fx, 0);
    f1 = n2d_remquof(fx, fy, &q1);
    f2 = remquof(fx, fy, &q2);
    expect(errf(f1, f2) == 0 && (isnan(f1) || (q1 - q2) % 8 == 0), "remquof", fx, fy);
    if (fabs((double)fx) < 0x1p62) {
        expect(n2d_lroundf(fx) == lroundf(fx), "lroundf", fx, 0);
        expect(n2d_lrintf(fx) == lrintf(fx), "lrintf", fx, 0);
        expect(n2d_llroundf(fx) == llroundf(fx), "llroundf", fx, 0);
        expect(n2d_llrintf(fx) == llrintf(fx), "llrintf", fx, 0);
    }
}

int main(int argc, char **argv)
{
    long n = argc > 1 ? atol(argv[1]) : 100000, i;
    size_t a, b;

    if (argc > 2 && !(samples = fopen(argv[2], "w"))) {
        perror(argv[2]);
        return 2;
    }

    if (argc > 3 && (keep_max = atol(argv[3])) > KEEP)
        keep_max = KEEP;

    specials();
    for (a = 0; a < NSPECIAL; a++)
        for (b = 0; b < NSPECIAL; b++)
            one_other(special[a], special[b]);
    for (i = 0; i < n; i++) {
        double x, y;
        x = gen1(DOM_ROUND);
        gen2(PAIR_MOD, &x, &y);
        if (i & 1)
            x = gen1(DOM_ROUND);
        one_other(x, y);
    }
    if (bad_other)
        failures++;

    printf("## double, against the host libm\n\n");
    printf("Distance in units of the last place (doubles between the two results).\n\n");
    printf("| function | cases | 0 | 1 | 2 | 3+ | max | worst arguments |\n");
    printf("|---|---|---|---|---|---|---|---|\n");
#define D1(name, exact, dom) run1(#name, n2d_##name, name, exact, dom, n);
#define D2(name, exact, dom) run2(#name, n2d_##name, name, exact, dom, n);
#include "funcs.def"
#undef D1
#undef D2

    printf("\n## float, against the host double function\n\n");
    printf("Error in float ulps.\n\n");
    printf("| function | cases | <=0.5 | <=0.501 | <=1 | >1 | max | worst arguments |\n");
    printf("|---|---|---|---|---|---|---|---|\n");
#define D1(name, exact, dom) run1f(#name, n2d_##name##f, name, exact, dom, n);
#define D2(name, exact, dom) run2f(#name, n2d_##name##f, name, name##f, exact, dom, n);
#include "funcs.def"
#undef D1
#undef D2

    printf("\nOther signatures (frexp modf scalbn ldexp scalbln ilogb remquo lround lrint llround llrint,\n");
    printf("classification, and their float forms): %ld cases, %ld mismatches.\n",
           n + (long)(NSPECIAL * NSPECIAL), bad_other);
    printf("Special cases: every pair of %d special values: %s.\n", (int)NSPECIAL,
           failures ? "see failures" : "all as the host");
    if (samples)
        fclose(samples);
    fprintf(stderr, "host_test: %ld cases per function, %d failures\n", n, failures);
    return failures != 0;
}
