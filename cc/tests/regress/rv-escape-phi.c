/* Review finding 1: a slot whose address reaches a loop phi through its back edge
 * (the address is computed later in the loop body than the phi) was not seen as
 * escaped, so stores through the pointer were ignored by load forwarding. */
#include <stdio.h>

volatile int vn = 3;

static void sink(int *p) { *p = 99; }

static int f1(int n)
{
    int a[4] = {1, 1, 1, 1}, x = 0, i;
    int *p = &x;

    for (i = 0; i < n; i++) {
        *p = 7;
        p = &a[i & 3];
    }
    return a[0] + a[1] + a[2] + a[3] + x;
}

static int f2(int n)
{
    int a[4] = {1, 1, 1, 1}, x = 0, i;
    int *p = &x;

    for (i = 0; i < n; i++)
        p = &a[i & 3];
    sink(p);
    return a[0] + a[1] + a[2] + a[3] + x;
}

static int f3(int n)
{
    int a = 1, b = 2, c = 3, i;
    int *p = &c;

    for (i = 0; i < n; i++) {
        *p += 10;
        p = i & 1 ? &a : &b;
    }
    return a * 10000 + b * 100 + c;
}

struct pair { int v; int w; };

static int f4(int n)
{
    struct pair s = {1, 2}, t = {3, 4};
    struct pair *p = &t;
    int i, r = 0;

    for (i = 0; i < n; i++) {
        r += s.w;
        p->w = r + 5;
        p = &s;
    }
    return r * 100 + s.w + t.w;
}

static int f5(int n)
{
    char buf[8] = "abcdefg";
    char one = 'x';
    char *p = &one;
    int i = 0;

    do {
        *p = (char)('0' + i);
        p = buf + i;
    } while (++i < n);
    return buf[0] + buf[1] * 3 + buf[2] * 5 + one * 7;
}

int main(void)
{
    int n;

    for (n = 0; n < 6; n++)
        printf("%d: %d %d %d %d %d\n", n, f1(n + vn - 3), f2(n + vn - 3), f3(n + vn - 3), f4(n + vn - 3),
               f5(n + vn - 3));
    return 0;
}
