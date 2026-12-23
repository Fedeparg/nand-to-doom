/* sscanf against glibc, on inputs where C99 and glibc agree. */
#include "t.h"

int n2d_sscanf(const char *, const char *, ...);
int n2d_snprintf(char *, size_t, const char *, ...);

#define OUT 6
struct res {
    int r;
    uint64_t b[OUT][8];
};

static void cmp(const char *in, const char *fmt, struct res *a, struct res *b)
{
    /* the suppressed-conversion deviation described in main() */
    if (!strncmp(fmt, "%*d", 3) && b->r == -1 && a->r == 0)
        b->r = 0;
    CHECK(a->r == b->r && !memcmp(a->b, b->b, sizeof a->b), "sscanf(\"%s\", \"%s\"): %d/%d", in, fmt,
          a->r, b->r);
}

#define S(in, fmt) do { \
        struct res a, b; \
        memset(&a, 0x55, sizeof a); memset(&b, 0x55, sizeof b); \
        a.r = n2d_sscanf(in, fmt, (void *)a.b[0], (void *)a.b[1], (void *)a.b[2], (void *)a.b[3], \
                         (void *)a.b[4], (void *)a.b[5]); \
        b.r = sscanf(in, fmt, (void *)b.b[0], (void *)b.b[1], (void *)b.b[2], (void *)b.b[3], \
                     (void *)b.b[4], (void *)b.b[5]); \
        cmp(in, fmt, &a, &b); \
    } while (0)

int main(int argc, char **argv)
{
    static const char *ints[] = { "%d%n", "%i%n", "%u%n", "%x%n", "%o%n", "%hd%n", "%hhd%n", "%ld%n",
        "%lld%n", "%zu%n", "%3d%d%n", "%*d %d%n", "%5i%n", "%jd%n", "%td%n" };
    long it;
    T_INIT();

    S("12 -34 0x1f", "%d %d %x %n");
    S("hello world", "%s %s");
    S("hello", "%3s%s%n");
    S("abc", "%c%c%c%c");
    S("abcdef", "%4c%n");
    S("aaabbb]^-", "%[a]%[^-]%n");
    S("abc123def", "%[a-z]%[0-9]%[a-z]");
    S("]x", "%[]]%c");
    S("   x", "%c");
    S("   x", " %c");
    S("", "%d");
    S("   ", "%d");
    S("x", "%d");
    S("", "%n");
    S("5", "%d%d%n");
    S("5 %", "%d %%%n");
    S("a=5,b=6", "a=%d,b=%d");
    S("a=5;b=6", "a=%d,b=%d");
    S("3.5 -2e3 0x1p4 inf", "%f %lf %a %g");
    S(".5 5. +5e-2", "%lg %le %lf%n");
    S("-infinity nan", "%lf%f");
    S("1e+ 2", "%*d%n");
    S("(nil)", "%d");
    {
        /* C99 7.19.6.2: a partial item is a matching failure, not an input
         * failure, and a suppressed conversion still completes. glibc returns
         * EOF for these. */
        int v = 0;
        float f = 0;
        CHECK(n2d_sscanf("-", "%d", &v) == 0, "lone sign");
        CHECK(n2d_sscanf("+.", "%f", &f) == 0, "sign and point");
        CHECK(n2d_sscanf("5", "%*d %d", &v) == 0, "EOF after suppressed");
        {
            char five[8];
            CHECK(n2d_sscanf("0x", "%5c", five) == 0, "short %%c field");
        }
    }
    S("ab", "abc%d");
    S("07 010 0xff", "%i %i %i");
    S("4294967295", "%u");
    S("  42abc", "%d%s%n");
    S("123456789", "%2d%3d%*2d%d%n");

    S("(nil) 0x10 (nil", "%p %p%n %p");
    /* the payload is up to the implementation: only what is consumed is compared */
    S("nan(12)x nan() nan(a_9)y", "%*lf%c %lf %*lf%c%n");
    S("nan(1+2) 3", "%lf %n");
    S("nan(12", "%lf%n");
    {   /* numbers of any length */
        static char big[5000];
        int n;
        for (n = 100; n < 4000; n = n * 3 / 2) {
            memset(big, '0', (size_t)n);
            strcpy(big + n, "125e2 77");
            S(big, "%lf %d%n");
            S(big, "%d %n");
            big[0] = '1';
            sprintf(big + n, "e-%d 77", n);
            S(big, "%lf %d%n");
            S(big, "%*lf%n");
        }
    }

    for (it = 0; it < 4000 * t_scale; it++) {
        char in[80];
        const char *fmt = ints[rn(sizeof ints / sizeof *ints)];
        long long v = (long long)(rnd() >> (1 + rn(60)));
        if (rn(2))
            v = -v;
        switch (rn(5)) {
        case 0: snprintf(in, sizeof in, "  %lld %d", v, (int)rn(100)); break;
        case 1: snprintf(in, sizeof in, "%llx;", (unsigned long long)v >> 1); break;
        case 2: snprintf(in, sizeof in, "0%llo %u", (unsigned long long)v >> 1, rn(10)); break;
        case 3: snprintf(in, sizeof in, "%+d%c%d", (int)rn(1000) - 500, "x 9."[rn(4)], (int)rn(99)); break;
        default: snprintf(in, sizeof in, "\t\n%lld", v); break;
        }
        S(in, fmt);
    }
    for (it = 0; it < 3000 * t_scale; it++) {
        char in[96];
        union { uint64_t u; double d; } x;
        x.u = rnd();
        snprintf(in, sizeof in, rn(2) ? "%.*g %u" : "%.*e,%u", (int)rn(20), x.d, rn(10));
        S(in, "%lf%n");
        S(in, "%f %n");
        S(in, "%lf %d");
    }
    return t_done("scanf");
}
