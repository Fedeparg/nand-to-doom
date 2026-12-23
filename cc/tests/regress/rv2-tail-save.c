/* A value that stays in a caller-saved register across a call is stored before the call
 * and loaded back after it. Such a call cannot become a tail call: the value would be
 * lost, and the saves around every later call of the function with it. */
#include <stdio.h>

static int calls;

__attribute__((noinline)) static int clobber(void)
{
    calls++;
    return 0x5a5a5a5a;
}

__attribute__((noinline)) static long long clobber_wide(void)
{
    calls++;
    return 0x1111111122222222LL;
}

static int (*volatile hidden)(void) = clobber;

/* the result is the argument, still in a0 */
__attribute__((noinline)) static int keep(int x, int c)
{
    if (c) {
        clobber();
        return x;
    }
    return 0;
}

__attribute__((noinline)) static long long keep_wide(long long x, int c)
{
    if (c) {
        clobber_wide();
        return x;
    }
    return -1;
}

__attribute__((noinline)) static int keep_indirect(int x, int c)
{
    if (c) {
        hidden();
        return x;
    }
    return 0;
}

/* the second call is not in tail position and has its own save */
__attribute__((noinline)) static int later(int x, int c)
{
    if (c == 1) {
        clobber();
        return x;
    }
    if (c == 2) {
        clobber();
        return x + 1;
    }
    return 0;
}

/* a real tail call next to one that is not */
__attribute__((noinline)) static int mixed(int x, int c)
{
    if (c == 1)
        return clobber();
    if (c == 2) {
        clobber();
        return x;
    }
    return x - 1;
}

int main(void)
{
    printf("%d %d\n", keep(5, 1), keep(7, 0));
    printf("%lld %lld\n", keep_wide(0x123456789abcdefLL, 1), keep_wide(3, 0));
    printf("%d %d\n", keep_indirect(11, 1), keep_indirect(13, 0));
    printf("%d %d %d\n", later(21, 1), later(22, 2), later(23, 0));
    printf("%x %d %d\n", (unsigned)mixed(31, 1), mixed(32, 2), mixed(33, 0));
    printf("%d\n", calls);
    return 0;
}
