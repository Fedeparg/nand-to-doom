/* Constant folding must give exactly what the generated code and libc/rt compute.
 * Self-checking (GCC folds out-of-range conversions differently): prints only failures. */
#include <stdio.h>

static int bad, count;

static void same(const char *what, const void *a, const void *b, int n)
{
    const unsigned char *p = a, *q = b;
    int i;
    count++;
    for (i = 0; i < n; i++)
        if (p[i] != q[i]) {
            bad++;
            printf("%s: folded and computed values differ\n", what);
            return;
        }
}

#define FOLD1(rt, t, op, x) { static rt f = op(t)(x); volatile t v = (x); rt r = op v; same(#rt " " #op " " #t " " #x, &f, &r, sizeof f); }
#define FOLD2(rt, t, x, op, y) { static rt f = (t)(x) op (t)(y); volatile t v = (x), w = (y); rt r = v op w; \
    same(#t " " #x " " #op " " #y, &f, &r, sizeof f); }
#define INTS(x) FOLD1(int, double, (int), x) FOLD1(unsigned, double, (unsigned), x) \
    FOLD1(long long, double, (long long), x) FOLD1(unsigned long long, double, (unsigned long long), x) \
    FOLD1(int, float, (int), x) FOLD1(unsigned, float, (unsigned), x) FOLD1(long long, float, (long long), x) \
    FOLD1(unsigned long long, float, (unsigned long long), x) FOLD1(unsigned char, double, (unsigned char), x) \
    FOLD1(short, double, (short), x) FOLD1(_Bool, double, (_Bool), x) FOLD1(float, double, (float), x) \
    FOLD1(double, float, (double), x) FOLD1(double, double, -, x)
#define PAIR1(t, x, y) FOLD2(t, t, x, +, y) FOLD2(t, t, x, -, y) FOLD2(t, t, x, *, y) FOLD2(t, t, x, /, y) \
    FOLD2(int, t, x, <, y) FOLD2(int, t, x, <=, y) FOLD2(int, t, x, >, y) FOLD2(int, t, x, >=, y) \
    FOLD2(int, t, x, ==, y) FOLD2(int, t, x, !=, y)
#define PAIR(x, y) PAIR1(double, x, y) PAIR1(float, x, y)
#define IPAIR1(t, x, y) FOLD2(t, t, x, +, y) FOLD2(t, t, x, -, y) FOLD2(t, t, x, *, y) FOLD2(t, t, x, /, y) \
    FOLD2(t, t, x, %, y) FOLD2(t, t, x, &, y) FOLD2(t, t, x, |, y) FOLD2(t, t, x, ^, y) FOLD2(int, t, x, <, y) \
    FOLD2(int, t, x, >=, y) FOLD2(t, t, x, <<, (y) & 31) FOLD2(t, t, x, >>, (y) & 31) FOLD1(t, t, ~, x) FOLD1(t, t, -, x) \
    FOLD1(double, t, (double), x) FOLD1(float, t, (float), x)
#define IPAIR(x, y) IPAIR1(int, x, y) IPAIR1(unsigned, x, y) IPAIR1(long long, x, y) IPAIR1(unsigned long long, x, y)
#define INF (1e308 * 10)
#define NAN (INF - INF)

int main(void)
{
    INTS(0.0) INTS(-0.0) INTS(1.99) INTS(-1.99) INTS(300.5) INTS(3e9) INTS(-3e9) INTS(1e15) INTS(-1e15)
    INTS(1e19) INTS(1e30) INTS(-1e30) INTS(INF) INTS(-INF) INTS(NAN) INTS(1e-40) INTS(1e-310) INTS(0.1)
    INTS(2147483647.5) INTS(4294967295.5) INTS(16777217.0) INTS(1.1754943e-38) INTS(3.4028235677973366e38)
    PAIR(0.0, -0.0) PAIR(1.0, 3.0) PAIR(0.1, 0.2) PAIR(-1e300, 1e300) PAIR(1e-300, 1e-20) PAIR(INF, 1.0)
    PAIR(INF, INF) PAIR(NAN, 1.0) PAIR(1.0, NAN) PAIR(1.0, 0.0) PAIR(-1.0, 0.0) PAIR(0.0, 0.0) PAIR(1e-40, 1e-41)
    PAIR(16777216.0, 1.0) PAIR(9007199254740992.0, 1.0) PAIR(5e-324, 0.5) PAIR(1.5, -1.5) PAIR(3e38, 3e38)
    IPAIR(1, 2) IPAIR(-1, 2) IPAIR(-7, 3) IPAIR(7, -3) IPAIR(0x7fffffff, 1) IPAIR(-0x7fffffff - 1, 3)
    IPAIR(0x123456789abcdefll, 0xfedcba987ll) IPAIR(0x7fffffffffffffffll, -5) IPAIR(-0x7fffffffffffffffll - 1, 7)
    IPAIR(0xffffffffu, 0x80000001u) IPAIR(1000000007, 998244353) IPAIR(0x8000000080000401ull, 9)
    printf("%d comparisons\n", count);
    return bad != 0;
}
