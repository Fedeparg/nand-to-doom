/* The test that ends a loop may be rewritten as "the address has not reached its last
 * value" only if it runs for every value of the counter. Where some iterations skip it,
 * the counter can pass the limit, and the loop still has to end at the next test. */
#include <stdio.h>

static int a[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
static int checked[16] = { 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1 };

__attribute__((noinline)) static int up(int n)
{
    int s = 0, i = 0;

    if (0 < n)
        for (;;) {
            s += a[i];
            if (checked[i] && !(i < n))
                break;
            i++;
        }
    return s;
}

__attribute__((noinline)) static int up_unsigned(unsigned n)
{
    unsigned i = 0;
    int s = 0;

    if (0 < n)
        for (;;) {
            s += a[i];
            if (checked[i] && !(i < n))
                break;
            i++;
        }
    return s;
}

__attribute__((noinline)) static int up_inclusive(int n)
{
    int s = 0, i = 0;

    if (0 <= n)
        for (;;) {
            s += a[i];
            if (checked[i] && !(i <= n))
                break;
            i++;
        }
    return s;
}

__attribute__((noinline)) static int down(int n)
{
    int s = 0, i = 15;

    if (n < 15)
        for (;;) {
            s += a[i];
            if (checked[15 - i] && !(n < i))
                break;
            i--;
        }
    return s;
}

__attribute__((noinline)) static int constant_end(void)
{
    int s = 0, i = 0;

    for (;;) {
        s += a[i];
        if (checked[i] && !(i < 3))
            break;
        i++;
    }
    return s;
}

__attribute__((noinline)) static int by_two(void)
{
    int s = 0, i = 0;

    for (;;) {
        s += a[i];
        if (checked[i + 1] && !(i < 3))
            break;
        i += 2;
    }
    return s;
}

/* tested on every iteration: these may be rewritten, and must still be right */
__attribute__((noinline)) static int every(int n)
{
    int s = 0, i = 0;

    if (0 < n)
        for (;;) {
            s += a[i];
            i++;
            if (!(i < n))
                break;
        }
    return s;
}

int main(void)
{
    printf("%d %d %d %d\n", up(3), up(6), up(9), up(0));
    printf("%d %d\n", up_unsigned(3), up_unsigned(7));
    printf("%d %d\n", up_inclusive(2), up_inclusive(5));
    printf("%d %d\n", down(12), down(9));
    printf("%d %d\n", constant_end(), by_two());
    printf("%d %d %d\n", every(1), every(5), every(16));
    return 0;
}
