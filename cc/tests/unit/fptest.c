/* Host-only check of ncc1's constant folder (fp.c) against the host's IEEE unit
 * and strtod. Judge code: may use double, unlike ncc1 itself. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ncc1.h"

static int bad;
static uint64_t a, b;

void ice(const char *w)
{
    puts(w);
    abort();
}

static uint64_t db(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static double bd(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static uint32_t fb(float d) { uint32_t u; memcpy(&u, &d, 4); return u; }
static float bf(uint32_t u) { float d; memcpy(&d, &u, 4); return d; }

static uint64_t r64(void)
{
    uint64_t r = 0;
    int i;
    for (i = 0; i < 5; i++)
        r = r << 15 ^ (unsigned)rand();
    return r;
}

static void ck(const char *n, uint64_t x, uint64_t y)
{
    if (x == y || (bd(x) != bd(x) && bd(y) != bd(y)))
        return;
    bad++;
    printf("%s %llx %llx: got %llx want %llx\n", n, (unsigned long long)a, (unsigned long long)b,
           (unsigned long long)x, (unsigned long long)y);
}

static void ckf(const char *n, uint64_t xx, uint32_t y)
{
    uint32_t x = (uint32_t)xx;
    if (x == y || (bf(x) != bf(x) && bf(y) != bf(y)))
        return;
    bad++;
    printf("%s (float) %llx %llx: got %x want %x\n", n, (unsigned long long)a,
           (unsigned long long)b, x, y);
}

static void lit(const char *s)
{
    int ok;
    ck(s, fp_parse(FP64, s, &ok), db(strtod(s, NULL)));
    ckf(s, fp_parse(FP32, s, &ok), fb(strtof(s, NULL)));
    if (!ok)
        bad++;
}

int main(int argc, char **argv)
{
    long i, n = argc > 1 ? atol(argv[1]) : 200000;
    static const char *const fm[] = {"%.17g", "%.3e", "%.25e", "%.10g", "%a"};
    static const char *const fixed[] = {
        "4.9406564584124654e-324", "2.4703282292062328e-324", "2.4703282292062327e-324",
        "1e400000", "1e-400000", "1.7976931348623158e308", "1.7976931348623159e308",
        "2.2250738585072011e-308", "3.4028235677973366e38", "3.4028235677973365e38",
        "9007199254740993", "9007199254740992.99999999999999999999", "0x1p-1074", "0x1.8p-1075",
        "0x1p-1075", "0x.1p4", "0x1.fffffffffffff8p1023", ".5", "5.", "0e10", "16777217", "0.1"
    };

    for (i = 0; i < (long)(sizeof fixed / sizeof fixed[0]); i++)
        lit(fixed[i]);
    for (i = 0; i < n && bad < 20; i++) {
        uint32_t fa, fc;
        double x, y;
        a = r64();
        b = r64();
        if (i % 3 == 1)
            b = (b & 0x800fffffffffffffu)
                | (((a >> 52 & 0x7ff) + (uint64_t)(rand() % 130) - 65) & 0x7ff) << 52;
        if (i % 7 == 1)
            a &= 0x800fffffffffffffu;
        if (i % 5 == 0)
            a &= 0xffffffff00000000u;
        ck("add", fp_add(FP64, a, b), db(bd(a) + bd(b)));
        ck("sub", fp_sub(FP64, a, b), db(bd(a) - bd(b)));
        ck("mul", fp_mul(FP64, a, b), db(bd(a) * bd(b)));
        ck("div", fp_div(FP64, a, b), db(bd(a) / bd(b)));
        ckf("d2f", fp_conv(FP64, FP32, a), fb((float)bd(a)));
        x = bd(a);
        y = bd(b);
        if (fp_cmp(FP64, a, b) != (x != x || y != y ? 2 : x < y ? -1 : x > y))
            ck("cmp", 0, 1);
        fa = (uint32_t)(a >> 8);
        fc = (uint32_t)(b >> 8);
        if (i % 3 == 0)
            fc = (fc & 0x807fffffu) | (((fa >> 23 & 255) + (uint32_t)(rand() % 60) - 30) & 255) << 23;
        a = fa;
        b = fc;
        ckf("add", fp_add(FP32, fa, fc), fb(bf(fa) + bf(fc)));
        ckf("mul", fp_mul(FP32, fa, fc), fb(bf(fa) * bf(fc)));
        ckf("div", fp_div(FP32, fa, fc), fb(bf(fa) / bf(fc)));
        ck("f2d", fp_conv(FP32, FP64, fa), db(bf(fa)));
        a = r64() >> (rand() % 64);
        ck("u64->d", fp_from_int(FP64, a, 0), db((double)a));
        ck("s64->d", fp_from_int(FP64, a, 1), db((double)(int64_t)a));
        ckf("u64->f", fp_from_int(FP32, a, 0), fb((float)a));
        b = fp_from_int(FP64, a >> 3, 1);
        if (fp_to_int(FP64, b, 1, 64) != (uint64_t)(int64_t)bd(b))
            ck("d->s64", 0, 1);
        if (i % 10 == 0) {
            char s[64];
            snprintf(s, sizeof s, fm[i / 10 % 5], bd(r64() & 0x7fffffffffffffffu));
            if (s[0] >= '0' && s[0] <= '9')
                lit(s);
            snprintf(s, sizeof s, "%d.%dE%d", rand() % 1000, rand(), rand() % 80 - 45);
            lit(s);
        }
    }
    printf("fptest: %ld rounds, %d bad\n", i, bad);
    return bad != 0;
}
