/* One table of everything the target smoke test calls, shared with the host
 * program that precomputes the expected results. Operands and results travel
 * as 64-bit patterns (a float in the low half). */
typedef unsigned long long vbits;

static double v_d(vbits v)
{
    union { vbits u; double f; } x;
    x.u = v;
    return x.f;
}

static float v_f(vbits v)
{
    union { unsigned int u; float f; } x;
    x.u = (unsigned int)v;
    return x.f;
}

/* NaN results are only compared for NaN-ness */
static vbits r_d(double f)
{
    union { vbits u; double f; } x;
    x.f = f;
    if ((x.u & 0x7FFFFFFFFFFFFFFFULL) > 0x7FF0000000000000ULL)
        return 0x7FF8000000000000ULL;
    return x.u;
}

static vbits r_f(float f)
{
    union { unsigned int u; float f; } x;
    x.f = f;
    if ((x.u & 0x7FFFFFFFu) > 0x7F800000u)
        return 0x7FC00000u;
    return x.u;
}

#define D1(name, exact, dom) \
    static vbits op_##name(vbits a, vbits b) \
    { (void)b; return r_d(N2D_M(name)(v_d(a))); } \
    static vbits op_##name##f(vbits a, vbits b) \
    { (void)b; return r_f(N2D_M(name##f)(v_f(a))); }
#define D2(name, exact, dom) \
    static vbits op_##name(vbits a, vbits b) \
    { return r_d(N2D_M(name)(v_d(a), v_d(b))); } \
    static vbits op_##name##f(vbits a, vbits b) \
    { return r_f(N2D_M(name##f)(v_f(a), v_f(b))); }
#include "funcs.def"
#undef D1
#undef D2

/* other signatures: results folded into one word */
static vbits fold(vbits a, long long n) { return a ^ (vbits)n * 0x9E3779B97F4A7C15ULL; }
/* long is 32 bits on the target and 64 on the host: compare the saturated
 * value, which the target computes itself */
static vbits sat32(long v)
{
    if (v > 2147483647L)
        v = 2147483647L;
    if (v < -2147483647L - 1)
        v = -2147483647L - 1;
    return (vbits)(long long)v;
}
static int to_n(vbits b) { return (int)(unsigned int)b % 3000; }

static vbits op_lround(vbits a, vbits b) { (void)b; return sat32(N2D_M(lround)(v_d(a))); }
static vbits op_lrint(vbits a, vbits b) { (void)b; return sat32(N2D_M(lrint)(v_d(a))); }
static vbits op_lroundf(vbits a, vbits b) { (void)b; return sat32(N2D_M(lroundf)(v_f(a))); }
static vbits op_lrintf(vbits a, vbits b) { (void)b; return sat32(N2D_M(lrintf)(v_f(a))); }
static vbits op_llround(vbits a, vbits b) { (void)b; return (vbits)N2D_M(llround)(v_d(a)); }
static vbits op_llrint(vbits a, vbits b) { (void)b; return (vbits)N2D_M(llrint)(v_d(a)); }
static vbits op_scalbn(vbits a, vbits b) { return r_d(N2D_M(scalbn)(v_d(a), to_n(b))); }
static vbits op_scalbnf(vbits a, vbits b) { return r_f(N2D_M(scalbnf)(v_f(a), to_n(b) / 8)); }
static vbits op_ilogb(vbits a, vbits b) { (void)b; return (vbits)(long long)N2D_M(ilogb)(v_d(a)); }
static vbits op_frexp(vbits a, vbits b)
{
    int e;
    double m = N2D_M(frexp)(v_d(a), &e);
    (void)b;
    return fold(r_d(m), e);
}
static vbits op_modf(vbits a, vbits b)
{
    double i, f = N2D_M(modf)(v_d(a), &i);
    (void)b;
    return fold(r_d(f), (long long)r_d(i));
}
static vbits op_remquo(vbits a, vbits b)
{
    int q;
    double r = N2D_M(remquo)(v_d(a), v_d(b), &q);
    return fold(r_d(r), r == r ? q % 8 : 0);
}
static vbits op_classify(vbits a, vbits b)
{
    double x = v_d(a);
    float f = v_f(b);
    return (vbits)(N2D_M(__fpclassify)(x) | N2D_M(__signbit)(x) << 3
                   | N2D_M(__isnan)(x) << 4 | N2D_M(__isinf)(x) << 5
                   | N2D_M(__isfinite)(x) << 6 | N2D_M(__fpclassifyf)(f) << 7
                   | N2D_M(__signbitf)(f) << 10);
}

static const struct op {
    const char *name;
    vbits (*fn)(vbits a, vbits b);
    int flt, two; /* operand format and count, for the generator */
} ops[] = {
#define D1(name, exact, dom) { #name, op_##name, 0, 0 }, { #name "f", op_##name##f, 1, 0 },
#define D2(name, exact, dom) { #name, op_##name, 0, 1 }, { #name "f", op_##name##f, 1, 1 },
#include "funcs.def"
#undef D1
#undef D2
    { "lround", op_lround, 0, 0 }, { "lrint", op_lrint, 0, 0 },
    { "lroundf", op_lroundf, 1, 0 }, { "lrintf", op_lrintf, 1, 0 },
    { "llround", op_llround, 0, 0 }, { "llrint", op_llrint, 0, 0 },
    { "scalbn", op_scalbn, 0, 0 }, { "scalbnf", op_scalbnf, 1, 0 },
    { "ilogb", op_ilogb, 0, 0 }, { "frexp", op_frexp, 0, 0 },
    { "modf", op_modf, 0, 0 }, { "remquo", op_remquo, 0, 1 },
    { "classify", op_classify, 0, 0 }
};

#define NOPS ((int)(sizeof ops / sizeof ops[0]))
