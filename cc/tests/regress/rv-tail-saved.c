/* Review finding 4: a call followed by the return became a tail call even when a value
 * was kept in a caller-saved register across it. "return x" after a call without
 * arguments, on a path that is not always taken, keeps x in a0 with a reload after the
 * call; the move into a0 is then no code at all, the call looked like the last thing the
 * function does, and the tail call returned whatever the callee left in a0. */
#include <stdarg.h>
#include <stdio.h>

volatile int vz;
static unsigned n;

/* Variadic: stays a call at every level, and leaves other things in a0 and a1. */
static long long g(const char *s, ...)
{
    unsigned a = (unsigned)vz + 77u, b = a * 3u, c = b ^ 5u, d = c + a;

    n += a + b + c + d + (unsigned char)s[0];
    return 0x123456789abcll + n;
}

static void h(void)
{
    g("h");
    n = n * 3u + 1u;
}

static void (*volatile hp)(void) = h;   /* not inlined at any level */

static int f1(int x, int c) { if (c) { h(); return x; } return 0; }
static int f2(int x, int c) { if (c) { hp(); return x; } return 1; }
static long long f3(long long x, int c) { if (c) { h(); return x; } return -x; }
static long long f4(long long x, int c) { if (c) { hp(); return x; } return -x; }
static int f5(int x, int c) { if (c & 1) { hp(); return x; } if (c & 2) { hp(); hp(); return x; } return 2; }
static unsigned f6(unsigned x, unsigned c)
{
    while (c > 3u) {
        if (c & 1u) {
            hp();
            return x;
        }
        c >>= 1;
        hp();
    }
    return x + c;
}
static int f7(int x) { hp(); return x; }
static void *f8(void *p, int c) { if (c) { h(); return p; } return (void *)0; }
struct two { int a, b; };
static struct two f9(struct two t, int c) { if (c) { hp(); return t; } t.a = 3; return t; }

/* Called through these, so that the functions stay functions when inlining is on. */
static int (*volatile p1)(int, int) = f1, (*volatile p2)(int, int) = f2, (*volatile p5)(int, int) = f5;
static long long (*volatile p3)(long long, int) = f3, (*volatile p4)(long long, int) = f4;
static unsigned (*volatile p6)(unsigned, unsigned) = f6;
static int (*volatile p7)(int) = f7;
static void *(*volatile p8)(void *, int) = f8;
static struct two (*volatile p9)(struct two, int) = f9;

int main(void)
{
    static int obj[4];
    int k;

    for (k = 0; k < 6; k++) {
        int a = p1(k + 100 + vz, k & 1), b = p2(k + 200 + vz, k & 1);
        long long c = p3(k * 1000000007ll + vz, k & 1), d = p4(k * 1000000009ll + vz, k & 1);
        int e = p5(k + 300 + vz, k & 3), i = p7(k + 400 + vz);
        unsigned f = p6((unsigned)k + 500u, (unsigned)k * 5u + (unsigned)vz);
        int *p = p8(&obj[k & 3], k & 1);
        struct two t = {0, 0}, u;

        t.a = k + 600;
        t.b = k + 700 + vz;
        u = p9(t, k & 1);
        printf("%d: %d %d %lld %lld %d %u %d %d %d %d %u\n", k, a, b, c, d, e, f, i, p ? (int)(p - obj) : -1, u.a, u.b, n);
    }
    return 0;
}
