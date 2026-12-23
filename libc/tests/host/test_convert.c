/* strto*, ato*, qsort, bsearch, abs/div */
#include <limits.h>
#include <inttypes.h>
#include "t.h"

long n2d_strtol(const char *, char **, int);
unsigned long n2d_strtoul(const char *, char **, int);
long long n2d_strtoll(const char *, char **, int);
unsigned long long n2d_strtoull(const char *, char **, int);
int n2d_atoi(const char *);
long n2d_atol(const char *);
long long n2d_atoll(const char *);
void n2d_qsort(void *, size_t, size_t, int (*)(const void *, const void *));
void *n2d_bsearch(const void *, const void *, size_t, size_t, int (*)(const void *, const void *));

static void one(const char *s, int base)
{
    char *e1, *e2;
#define CMP(fn, fmt) do { \
        errno = 0; n2d_errno = 0; \
        e1 = e2 = NULL; \
        __typeof__(fn(s, &e1, base)) a = n2d_##fn(s, &e1, base); \
        int err1 = n2d_errno; \
        __typeof__(a) b = fn(s, &e2, base); \
        CHECK(a == b && e1 == e2 && err1 == errno, #fn "(\"%s\",%d): " fmt "/" fmt " end %d/%d errno %d/%d", \
              s, base, a, b, (int)(e1 - s), (int)(e2 - s), err1, errno); \
    } while (0)
    CMP(strtol, "%ld");
    CMP(strtoul, "%lu");
    CMP(strtoll, "%lld");
    CMP(strtoull, "%llu");
}

static int cmp_int(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

static int cmp_bytes3(const void *a, const void *b) { return memcmp(a, b, 3); }
static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

int main(int argc, char **argv)
{
    static const char *fixed[] = {
        "", " ", "0", "-0", "+0", "0x", "0x1", "0X1f", "0xg", "-0x", "08", "010", "+-1", "--1",
        "  \t\n -123abc", "2147483647", "2147483648", "-2147483648", "-2147483649",
        "4294967295", "4294967296", "-4294967295", "9223372036854775807",
        "9223372036854775808", "-9223372036854775808", "-9223372036854775809",
        "18446744073709551615", "18446744073709551616", "-18446744073709551615",
        "-18446744073709551616", "99999999999999999999999999999", "zz", "Zz9", " +0x10", "-z",
        "1111111111111111111111111111111111111111111111111111111111111111111"
    };
    static const int bases[] = { 0, 10, 16, 8, 2, 36 };
    size_t i, j;
    long it;
    T_INIT();

    for (i = 0; i < sizeof fixed / sizeof *fixed; i++)
        for (j = 0; j < sizeof bases / sizeof *bases; j++)
            one(fixed[i], bases[j]);
    for (it = 0; it < 6000 * t_scale; it++) {
        static const char a[] = "0123456789abcdefxzXZ +-";
        char s[90];
        int n = 0, len = (int)rn(rn(8) ? 24 : 80), base = rn(3) ? bases[rn(6)] : 2 + (int)rn(35);
        if (rn(5) == 0) s[n++] = ' ';
        if (rn(3) == 0) s[n++] = rn(2) ? '-' : '+';
        while (len--)
            s[n++] = rn(20) ? a[rn(base > 1 && base < 17 ? (unsigned)base : 16)] : a[rn(sizeof a - 1)];
        s[n] = 0;
        one(s, base);
        if (rn(2)) {
            snprintf(s, sizeof s, "%lld", (long long)(rnd() >> rn(64)) * (rn(2) ? 1 : -1));
            one(s, 10);
        }
        if (strtoll(s, NULL, 10) >= INT_MIN && strtoll(s, NULL, 10) <= INT_MAX)
            CHECK(n2d_atoi(s) == atoi(s), "atoi %s", s);
        CHECK(n2d_atol(s) == atol(s) && n2d_atoll(s) == atoll(s), "atol %s", s);
    }

    for (it = 0; it < 1500 * t_scale; it++) {
        static int a[3000], b[3000];
        size_t n = rn(it % 50 ? 100 : 3000), k;
        unsigned range = rn(2) ? 4 : 1000000, shape = rn(5);
        for (k = 0; k < n; k++) {
            int v = shape == 0 ? (int)k : shape == 1 ? (int)(n - k) : shape == 2 ? (int)(k < n / 2 ? k : n - k)
                    : (int)rn(range);
            a[k] = b[k] = v;
        }
        n2d_qsort(a, n, sizeof *a, cmp_int);
        qsort(b, n, sizeof *b, cmp_int);
        CHECK(!memcmp(a, b, n * sizeof *a), "qsort int n=%zu shape=%u", n, shape);
        {
            int key = n ? (rn(2) ? a[rn((unsigned)n)] : (int)rn(range)) : 1;
            int *p = n2d_bsearch(&key, a, n, sizeof *a, cmp_int);
            int *q = bsearch(&key, b, n, sizeof *b, cmp_int);
            CHECK(!p == !q && (!p || *p == key), "bsearch");
        }
    }
    for (it = 0; it < 300 * t_scale; it++) {
        unsigned char a[600], b[600];
        static char words[100][8];
        const char *p[100], *q[100];
        size_t n = rn(200), k;
        for (k = 0; k < 3 * n; k++)
            a[k] = b[k] = (unsigned char)rn(5);
        n2d_qsort(a, n, 3, cmp_bytes3);
        qsort(b, n, 3, cmp_bytes3);
        CHECK(!memcmp(a, b, 3 * n), "qsort 3-byte");
        n %= 100;
        for (k = 0; k < n; k++) {
            snprintf(words[k], 8, "%u", rn(500));
            p[k] = q[k] = words[k];
        }
        n2d_qsort(p, n, sizeof *p, cmp_str);
        qsort(q, n, sizeof *q, cmp_str);
        for (k = 0; k < n; k++)
            CHECK(!strcmp(p[k], q[k]), "qsort strings");
    }
    return t_done("convert");
}
