/* strtod/strtof against glibc, and %.17g / %a round trips. */
#include <math.h>
#include <float.h>
#include "t.h"

double n2d_strtod(const char *, char **);
float n2d_strtof(const char *, char **);
double n2d_atof(const char *);
int n2d_snprintf(char *, size_t, const char *, ...);

static uint64_t bits(double d) { union { double d; uint64_t u; } v; v.d = d; return v.u; }
static uint32_t fbits(float d) { union { float d; uint32_t u; } v; v.d = d; return v.u; }
static double from_bits(uint64_t u) { union { double d; uint64_t u; } v; v.u = u; return v.d; }

static void one(const char *s)
{
    char *e1, *e2;
    double a, b;
    float x, y;
    int err;

    errno = 0; n2d_errno = 0;
    a = n2d_strtod(s, &e1);
    err = n2d_errno;
    b = strtod(s, &e2);
    CHECK((isnan(a) && isnan(b) && !signbit(a) == !signbit(b)) || bits(a) == bits(b),
          "strtod(\"%.90s\") = %a / %a", s, a, b);
    CHECK(e1 == e2, "strtod end \"%.90s\" %d/%d", s, (int)(e1 - s), (int)(e2 - s));
    CHECK(err == errno, "strtod errno \"%.90s\" %d/%d", s, err, errno);
    errno = 0; n2d_errno = 0;
    x = n2d_strtof(s, &e1);
    err = n2d_errno;
    y = strtof(s, &e2);
    CHECK((isnan(x) && isnan(y)) || fbits(x) == fbits(y), "strtof(\"%.90s\") = %a / %a", s, x, y);
    CHECK(e1 == e2, "strtof end \"%.90s\"", s);
    CHECK(err == errno, "strtof errno \"%.90s\" %d/%d", s, err, errno);
}

/* The exact midpoint between two neighbours (x86 long double holds it), and
 * values just below and above it. */
static void halfway(double lo, double hi)
{
    static char s[1300], t[1400];
    long double mid = ((long double)lo + (long double)hi) / 2;
    char *e;
    size_t n;

    snprintf(s, sizeof s, "%.1100Le", mid);
    one(s);
    e = strchr(s, 'e');
    n = (size_t)(e - s);
    memcpy(t, s, n);
    t[n] = '1';
    strcpy(t + n + 1, e);
    one(t);
    while (n && s[n - 1] == '0')
        n--;
    if (n && s[n - 1] != '.') {
        memcpy(t, s, n);
        t[n - 1]--;
        t[n] = '9';
        strcpy(t + n + 1, e);
        one(t);
    }
}

int main(int argc, char **argv)
{
    static const char *fixed[] = {
        "", " ", ".", "-", "+.e1", "e5", "1", "-1", "0", "-0", "+0.0e99999", "1.", ".5", "1e", "1e+",
        "1.5e-3xyz", "  \n\t+3.25", "inf", "-INF", "infinity", "infinit", "nan", "-nan", "NaN(12_ab)",
        "nan(", "0x", "0x.", "0x1", "0x.8", "0x1.8p1", "-0X1.FFFFFFFFFFFFFP+1023", "0x1p-1074", "0x1p-1075",
        "0x1.0000000000001p-1075", "0x1.fffffffffffff8p+1023", "0x123456789abcdef0123456789.fp-30",
        "0x0.0000000000000000000000000000001p200", "1e309", "-1e309", "1e-400", "1e99999999999999999999",
        "0e99999999999999999999", "1e-99999999999999999999", "4.9406564584124654e-324",
        "2.4703282292062327e-324", "2.4703282292062328e-324", "1.7976931348623157e308",
        "1.7976931348623159e308", "2.2250738585072011e-308", "2.2250738585072014e-308",
        "9007199254740993", "9007199254740993.0000000000000000000000000000000000000000000001",
        "100000000000000000000000", "8.533e+68", "3.4028235e38", "3.4028236e38", "1.4e-45", "7e-46",
        "16777217", "000000000000000000000000000000000000000001.5",
        "0.000000000000000000000000000000000000000000000000015e50"
    };
    size_t i;
    long it;
    T_INIT();

    for (i = 0; i < sizeof fixed / sizeof *fixed; i++)
        one(fixed[i]);
    CHECK(n2d_atof("2.5") == 2.5, "atof");
    halfway(0.0, from_bits(1));
    halfway(from_bits(0x000fffffffffffffULL), from_bits(0x0010000000000000ULL));
    halfway(1.0, 1.0 + DBL_EPSILON);

    for (it = 0; it < 3000 * t_scale; it++) {
        char s[128], o[64];
        uint64_t u = rnd(), v;
        double d, r;
        int n, len, e;

        if (rn(5) == 0)
            u &= 0x801fffffffffffffULL;        /* subnormal range */
        d = from_bits(u);
        if (!isnan(d)) {
            n2d_snprintf(o, sizeof o, "%.17g", d);
            r = n2d_strtod(o, NULL);
            CHECK(bits(r) == u, "round trip %%.17g %s", o);
            n2d_snprintf(o, sizeof o, "%a", d);
            r = n2d_strtod(o, NULL);
            CHECK(bits(r) == u, "round trip %%a %s", o);
            one(o);
            snprintf(s, sizeof s, "%.*e", (int)rn(25), d);
            one(s);
            snprintf(s, sizeof s, "%.9g", (double)(float)d);
            one(s);
        }
        v = u & 0x7fffffffffffffffULL;
        if (v < 0x7fefffffffffffffULL && !rn(4))
            halfway(from_bits(v), from_bits(v + 1));
        if (!rn(4)) {
            union { uint32_t u; float f; } f, g;
            f.u = (uint32_t)rnd() & 0x7fffffffU;
            g.u = f.u + 1;
            if (f.u < 0x7f7fffffU)
                halfway(f.f, g.f);
        }
        /* random decimal strings */
        n = 0;
        if (rn(2))
            s[n++] = '-';
        len = 1 + (int)rn(40);
        e = (int)rn((unsigned)len);
        while (len--) {
            s[n++] = (char)('0' + rn(10));
            if (len == e && rn(2))
                s[n++] = '.';
        }
        n += snprintf(s + n, sizeof s - (size_t)n, "e%d", (int)rn(720) - 370);
        one(s);
    }
    return t_done("float");
}
