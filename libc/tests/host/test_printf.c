/* The formatting engine against glibc, through snprintf. */
#include <limits.h>
#include <math.h>
#include "t.h"

int n2d_snprintf(char *, size_t, const char *, ...);
int n2d_sprintf(char *, const char *, ...);

static char o1[4096], o2[4096];

/* format once with both and compare result and buffer */
#define CMP(size, fmt, ...) do { \
        int r1, r2; \
        memset(o1, 'Z', sizeof o1); memset(o2, 'Z', sizeof o2); \
        r1 = n2d_snprintf(o1, (size), fmt, __VA_ARGS__); \
        r2 = snprintf(o2, (size), fmt, __VA_ARGS__); \
        CHECK(r1 == r2 && !memcmp(o1, o2, sizeof o1), "\"%s\" size %zu: ours %d [%.80s] glibc %d [%.80s]", \
              fmt, (size_t)(size), r1, (size) ? o1 : "", r2, (size) ? o2 : ""); \
    } while (0)

/* up to two '*' arguments before the value */
#define CALL(val) do { \
        if (wstar && pstar) CMP(size, fmt, w, p, val); \
        else if (wstar) CMP(size, fmt, w, val); \
        else if (pstar) CMP(size, fmt, p, val); \
        else CMP(size, fmt, val); \
    } while (0)

static uint64_t rand_int(void)
{
    static const uint64_t edge[] = { 0, 1, 9, 10, 127, 128, 255, 256, 32767, 32768, 65535,
        2147483647U, 2147483648U, 4294967295U, 4294967296ULL, 9999999999ULL,
        0x7fffffffffffffffULL, 0x8000000000000000ULL, ~0ULL };
    if (!rn(4))
        return edge[rn(sizeof edge / sizeof *edge)];
    return rnd() >> rn(64);
}

static double rand_double(void)
{
    union { uint64_t u; double d; } v;
    switch (rn(8)) {
    case 0: v.u = rnd(); break;                                  /* any bit pattern */
    case 1: v.d = (double)(int64_t)(rnd() % 2000001) - 1000000; break;
    case 2: v.d = ((double)rn(2000000) - 1000000) / (double)(1u << rn(20)); break;  /* ties */
    case 3: v.d = ((double)rn(100000) + 0.5) * pow(10, (int)rn(20) - 10); break;
    case 4: {
        static const double e[] = { 0.0, -0.0, 1.0, 9.5, 99.5, 0.5, 1.5, 2.5, 1e-5, 1e-4, 9.999995e-5,
            999999.5, 1e6, 1e15, 1e16, 1e22, 1e23, 1.7976931348623157e308, 4.9406564584124654e-324,
            2.2250738585072014e-308, 2.2250738585072009e-308, 100.0, 1234567.0, 0.000123456 };
        v.d = e[rn(sizeof e / sizeof *e)];
        break;
    }
    case 5: v.d = INFINITY; if (rn(2)) v.d = NAN; if (rn(2)) v.d = -v.d; break;
    case 6: v.u = rnd() & 0x800fffffffffffffULL; break;          /* subnormals */
    default: v.d = (double)rnd() / (double)(rnd() | 1); break;
    }
    return v.d;
}

static void random_case(void)
{
    char fmt[64], *f = fmt;
    static const char convs[] = "diuoxXcsfFeEgGaAp%";
    static const char *lens[] = { "", "hh", "h", "l", "ll", "j", "z", "t" };
    char conv = convs[rn(sizeof convs - 2)];
    int isint = strchr("diuoxX", conv) != NULL, isflt = strchr("fFeEgGaA", conv) != NULL;
    int wstar = 0, pstar = 0, w = 0, p = 0, len = 0;
    size_t size = rn(6) ? 2000 : rn(40);

    *f++ = '[';
    *f++ = '%';
    if (conv != 'p') {
        if (!rn(4)) *f++ = '-';
        if (!rn(5) && (isflt || conv == 'd' || conv == 'i')) *f++ = '+';
        if (!rn(5) && (isflt || conv == 'd' || conv == 'i')) *f++ = ' ';
        if (!rn(4) && (isflt || strchr("oxX", conv))) *f++ = '#';
        if (!rn(4) && (isflt || isint)) *f++ = '0';
    } else if (!rn(4)) {
        *f++ = '-';
    }
    if (!rn(3)) {
        if (!rn(3)) {
            wstar = 1;
            w = (int)rn(60) - 20;
            *f++ = '*';
        } else {
            f += sprintf(f, "%u", 1 + rn(40));
        }
    }
    if (!rn(2) && (isint || isflt || conv == 's')) {
        *f++ = '.';
        if (!rn(4)) {
            pstar = 1;
            p = (int)rn(30) - 5;
            *f++ = '*';
        } else if (rn(5)) {
            f += sprintf(f, "%u", isflt && !rn(20) ? rn(800) : rn(22));
        }
    }
    if (isint) {
        len = (int)rn(8);
        f += sprintf(f, "%s", lens[len]);
    }
    if (isflt && !rn(6))
        *f++ = 'l';
    *f++ = conv;
    *f++ = ']';
    *f = 0;

    if (isint) {
        uint64_t v = rand_int();
        switch (len) {
        case 0: case 1: case 2: CALL((int)v); break;
        case 3: CALL((long)v); break;
        case 4: CALL((long long)v); break;
        case 5: CALL((intmax_t)v); break;
        case 6: CALL((size_t)v); break;
        default: CALL((ptrdiff_t)v); break;
        }
    } else if (isflt) {
        double v = rand_double();
        /* glibc deviates from C99 for %#g when rounding carries into the next
         * decade (it drops the zeros); covered by directed cases instead. */
        if ((conv == 'g' || conv == 'G') && strchr(fmt, '#') && isfinite(v) && v != 0) {
            char b[900];
            int q = pstar ? p : strchr(fmt, '.') ? atoi(strchr(fmt, '.') + 1) : 6;
            q = q < 0 ? 6 : q ? q : 1;
            snprintf(b, sizeof b, "%.*e", q - 1, v);
            if (atoi(strchr(b, 'e') + 1) != (int)floor(log10(fabs(v))))
                return;
        }
        CALL(v);
    } else if (conv == 'c') {
        int v = (int)rn(256);
        CALL(v);
    } else if (conv == 's') {
        static const char *s[] = { "", "a", "hello", "a longer string with spaces and more", "%d" };
        const char *v = s[rn(5)];
        CALL(v);
    } else {
        void *v = rn(5) ? (void *)(uintptr_t)rand_int() : NULL;
        CALL(v);
    }
}

int main(int argc, char **argv)
{
    long it;
    int i;
    T_INIT();

    CMP(100, "%d%%%c%s|%5.3s|%-8d|", 42, 'x', "yz", "abcdef", -7);
    CMP(100, "%#x %#o %#x %#.3o %.0d|%.0x|%#.0o|", 0, 0, 255, 8, 0, 0, 0);
    CMP(100, "%+05d %-+5d| % 05d %05.2d", 3, 3, -3, 7);
    CMP(100, "%hhd %hhu %hd %hu", 0x1ff, 0x1ff, 0x1ffff, 0x1ffff);
    CMP(0, "%d", 12345);
    CMP(1, "%d", 12345);
    CMP(5, "%s", "truncated here");
    CMP(100, "%s", (char *)NULL);
    CMP(100, "%10.4f|%-10.2e|%g|%G", 3.14159265, -2.5, 1e-10, 1e20);
    CMP(2000, "%.1100f", 4.9406564584124654e-324);
    CMP(2000, "%.780e", 2.2250738585072009e-308);
    CMP(2000, "%f %.0f %#.0f", 1.7976931348623157e308, 0.5, 2.0);
    CMP(100, "%a %a %a %a %.0a %.1a %.20a", 1.0, -0.0, 4.9406564584124654e-324, 1.7976931348623157e308,
        1.5, 0x1.f8p+3, 3.5);
    {
        int n1 = -1, n2 = -1;
        short h = -1;
        n2d_snprintf(o1, 100, "abc%n%5d%hn", &n1, 1, &h);
        snprintf(o2, 100, "abc%n%5d", &n2, 1);
        CHECK(n1 == n2 && h == 8 && !strcmp(o1, o2), "%%n");
    }
    n2d_snprintf(o1, 100, "%#g|%#.2G|%g", 999999.5, 99.96, 999999.5);
    CHECK(!strcmp(o1, "1.00000e+06|1.0E+02|1e+06"), "%%#g carry: %s", o1);
    CHECK(n2d_sprintf(o1, "%d-%s", 5, "x") == 3 && !strcmp(o1, "5-x"), "sprintf");
    /* every power of two and of ten */
    for (i = -1074; i < 1024; i++) {
        double d = ldexp(1.0, i);
        CMP(2000, "%.17g %.3e %f", d, d, d);
    }
    for (i = -323; i < 309; i++) {
        double d = pow(10, i);
        CMP(2000, "%g %.17g %.0e %.20e %.6f", d, d, d, d, d);
    }
    for (it = 0; it < 40000 * t_scale; it++)
        random_case();
    return t_done("printf");
}
