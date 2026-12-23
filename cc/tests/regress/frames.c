/* Large frames, many live values, far branches, deep expressions. */
#include <stdio.h>

static int bigframe(int n)
{
    char pad[5000]; int tail[600]; int i, s = 0;
    for (i = 0; i < 600; i++) tail[i] = i + n;
    for (i = 0; i < 5000; i++) pad[i] = (char)(i * n);
    for (i = 0; i < 600; i++) s += tail[i] ^ pad[i * 8];
    return s;
}
static long long many(int a, int b, int c, int d, int e, int f, int g, int h, long long i, double j, char k,
                      short l, unsigned char m, long long n, int o)
{
    char buf[3000];
    buf[2999] = k;
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + (long long)(j * 10) + 11 * buf[2999]
        + 12 * l + 13 * m + 14 * n + 15 * o;
}
static int f(int x) { return x + 1; }
static int press(int a, int b, int c)
{
    return ((a + b) * (b + c) - (a ^ c)) * ((a | b) + (b & c) * (a - c)) + ((a * a + b * b) - (c * c - a * b))
        * (((a + 1) * (b + 2) - (c + 3) * (a + 4)) ^ ((b + 5) * (c + 6) + (a + 7) * (b + 8)))
        + (f(a) + (f(b) + (f(c) + (f(a + b) + (f(b + c) + (f(a + c) + (f(a - b) + (f(b - c) + (f(c - a)
        + (f(1) + (f(2) + (f(3) + (f(4) + f(5))))))))))))));
}
#define T1(x) if (v == x) { v = v * 3 + x; w += v ^ x; t[x & 7] += v; } else { w -= x; t[(x + 1) & 7] ^= w; }
#define T4(x) T1(x) T1(x + 1) T1(x + 2) T1(x + 3)
#define T16(x) T4(x) T4(x + 4) T4(x + 8) T4(x + 12)
static int longfunc(int v)
{
    int w = 0, i, t[8] = {0};
    for (i = 0; i < 3; i++) {
        if (v < 0) goto out;
        T16(0) T16(16) T16(32) T16(48) T16(64)
        if (w == 12345) continue;
        v++;
    }
out:
    for (i = 0; i < 8; i++) w = w * 31 + t[i];
    return w;
}
int main(void)
{
    printf("%d %d\n", bigframe(3), bigframe(-7));
    printf("%lld\n", many(1, 2, 3, 4, 5, 6, 7, 8, 1ll << 33, 1.5, 'k', -3, 250, -9, 77));
    printf("%d %d\n", press(3, 5, 7), press(-11, 123456, 99));
    printf("%d %d %d\n", longfunc(5), longfunc(-1), longfunc(40));
    return 0;
}
