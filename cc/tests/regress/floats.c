/* Soft-float arithmetic, comparisons, conversions, constant folding. */
#include <stdio.h>

union du { double d; unsigned long long u; };
union fu { float f; unsigned u; };

static void pd(const char *s, double d)
{
    union du u;
    u.d = d;
    printf("%s %016llx\n", s, u.u);
}

static void pf(const char *s, float f)
{
    union fu u;
    u.f = f;
    printf("%s %08x\n", s, u.u);
}

double g = 0.1, h = -2.5e10, tiny = 5e-324, big = 1.7976931348623157e308;
float gf = 0.1f, hf = 16777216.0f;
double arr[] = {1, 2.5f, -3, 1e10, 1.0 / 3.0, 0x1.8p3, 1e-310};
static const float farr[4] = {1, 2, 3.75, 1e-40f};
long double ld = 1.25L;

static double poly(double x) { return ((x * 3 - 2) * x + 0.5) / (x + 1); }
static float mix(int i, float f, double d, long long l) { return i * f + (float)d - l; }

static void cmp(double a, double b)
{
    printf("%d%d%d%d%d%d ", a < b, a <= b, a > b, a >= b, a == b, a != b);
    printf("%d%d%d%d%d%d ", !(a < b), !(a <= b), !(a > b), !(a >= b), !(a == b), !(a != b));
    if (a < b) printf("lt ");
    if (a >= b) printf("ge ");
    if (!(a < b)) printf("nlt ");
    printf("%d %d %d\n", a ? 1 : 0, !a, a && b);
}

int main(void)
{
    double z = 0.0, inf = 1e308 * 10, nan = inf - inf, d;
    float f;
    unsigned long long ull = 0xfffffffffffff800ull;
    long long sll = -123456789012345ll;
    unsigned u = 4000000000u;
    int i;

    pd("g", g); pd("h", h); pd("tiny", tiny); pd("big", big); pf("gf", gf); pf("hf", hf);
    for (i = 0; i < 7; i++) pd("arr", arr[i]);
    for (i = 0; i < 4; i++) pf("farr", farr[i]);
    pd("ld", (double)(ld * 2));
    pd("add", g + h); pd("sub", g - h); pd("mul", g * h); pd("div", g / h); pd("neg", -g); pd("nz", -z);
    pf("fadd", gf + hf); pf("fmul", gf * hf); pf("fdiv", gf / 3); pf("fneg", -gf);
    pd("mixed", gf + g); pd("poly", poly(1.75)); pf("mix", mix(3, 1.5f, 2.25, 100));
    pd("const", 0.1 + 0.2 * 3 - 4 / 7.0); pf("constf", 0.1f + 0.2f * 3); pd("c2", (float)0.1);
    pd("i2d", (double)-5); pd("u2d", u); pd("ull2d", ull); pd("sll2d", sll); pf("u2f", u);
    pf("ull2f", ull); pf("sll2f", sll); pd("c2d", 'A');
    d = -3.99; f = 3.99f;
    printf("%d %d %u %lld %llu\n", (int)d, (int)f, (unsigned)3e9, (long long)-1e15, (unsigned long long)1e19);
    d = 3e9; printf("%u %lld ", (unsigned)d, (long long)d); d = 1e19; printf("%llu\n", (unsigned long long)d);
    d = 65.7; printf("%d %d %d %d\n", (char)d, (short)d, (_Bool)d, (unsigned char)d);
    d = 0.5; printf("%d %d\n", (int)d, (_Bool)d);
    cmp(1, 2); cmp(2, 1); cmp(1, 1); cmp(nan, 1); cmp(1, nan); cmp(nan, nan); cmp(z, -z); cmp(inf, big);
    cmp(-inf, z);
    d = 1; d += 1; d *= 2.5; d -= 0.5f; d /= 3; pd("compound", d); d++; pd("inc", d); pd("post", d--); pd("d", --d);
    i = 10; i *= 1.55; i += 0.9; i -= 0.5; printf("%d\n", i);
    f = 1; for (i = 0; i < 20; i++) f = f * 1.1f + 0.3; pf("loop", f);
    for (d = 0, i = 0; d < 1; d += 0.1) i++; printf("%d\n", i);
    printf("%f %e %g %.3f %10.2f|%-10.1f|\n", 3.14159, 31415.9, 0.0001, 2.0 / 3, 1e3, -2.55);
    printf("%d %d\n", 1.0 < 2, 0.0 == -0.0);
    printf("%d\n", (0.0 / z != 0.0 / z) + (1 ? 2 : 3.5) > 2.9);
    return 0;
}
