/* A block from alloca or a variable length array was given the address the stack pointer
 * has after making room for it: where the arguments that do not fit in registers are
 * stored for a call. The first call with more than eight words of arguments overwrote
 * the start of the newest block. It now lies above that area. */
#include <stdio.h>
#include <string.h>

static int f13(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j, int k, int l, int m)
{
    return (int)((unsigned)a + (unsigned)b + (unsigned)c + (unsigned)d + (unsigned)e + (unsigned)f + (unsigned)g + (unsigned)h
                 + (unsigned)i * 3u + (unsigned)j * 5u + (unsigned)k * 7u + (unsigned)l * 11u + (unsigned)m * 13u);
}
static long long w6(long long a, long long b, long long c, long long d, long long e, long long f)
{
    typedef unsigned long long u;
    return (long long)((u)a ^ (u)b * 3u ^ (u)c * 5u ^ (u)d * 7u ^ (u)e * 11u ^ (u)f * 13u);
}
static int (*volatile vf13)(int, int, int, int, int, int, int, int, int, int, int, int, int) = f13;
static long long (*volatile vw6)(long long, long long, long long, long long, long long, long long) = w6;

static unsigned sum(const unsigned char *p, int n)
{
    unsigned s = 0;
    int i;
    for (i = 0; i < n; i++)
        s = s * 31u + p[i];
    return s;
}

static unsigned with_alloca(int n)
{
    unsigned char *p = __builtin_alloca((unsigned)n);
    int i, r;
    for (i = 0; i < n; i++)
        p[i] = (unsigned char)(i + 1);
    r = vf13(1, 2, 3, 4, 5, 6, 7, 8, 0x11111111, 0x22222222, 0x33333333, 0x44444444, 0x55555555);
    return sum(p, n) ^ (unsigned)r;
}

static unsigned with_vla(int n)
{
    unsigned char p[n];
    int i;
    long long r;
    for (i = 0; i < n; i++)
        p[i] = (unsigned char)(i * 3 + 1);
    r = vw6(-1, 0x0102030405060708ll, -3, 0x1112131415161718ll, -5, 0x2122232425262728ll);
    return sum(p, n) ^ (unsigned)r ^ (unsigned)(r >> 32);
}

static unsigned many_args(int n)
{
    char buf[n * 8], text[160];
    int i;
    for (i = 0; i < n * 8; i++)
        buf[i] = (char)('a' + i % 26);
    buf[n * 8 - 1] = 0;
    sprintf(text, "%d %d %d %d %d %d %d %d %d %d %lld %s", 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 0x123456789all, buf + n * 8 - 9);
    printf("%s | %.12s\n", text, buf);
    return sum((unsigned char *)buf, n * 8);
}

int main(void)
{
    volatile int n = 24;
    printf("%u %u\n", with_alloca(n), with_alloca(1));
    printf("%u %u\n", with_vla(n), with_vla(3));
    printf("%u\n", many_args(n / 8));
    return 0;
}
