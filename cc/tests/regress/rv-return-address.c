/* __builtin_return_address(0) was a copy of the register ra at the place of the
 * builtin: after any call in the function that is an address inside the function
 * itself. It is now read from where the function saved ra on entry. */
#include <stdio.h>

static void (*volatile sink)(int);
static void *volatile seen[8];
static void nothing(int x) { (void)x; }

__attribute__((noinline)) static int probe(int x)
{
    seen[0] = __builtin_return_address(0);
    sink(x);
    seen[1] = __builtin_return_address(0);
    sink(x + 1);
    seen[2] = __builtin_return_address(0);
    return x;
}

__attribute__((noinline)) static void *after_a_call(int x)
{
    sink(x);
    return __builtin_return_address(0);
}

__attribute__((noinline)) static void *leaf(void)
{
    return __builtin_return_address(0);
}

__attribute__((noinline)) static void *variadic(int n, ...)
{
    sink(n);
    return __builtin_return_address(0);
}

__attribute__((noinline)) static void *with_frame(int n)
{
    volatile char big[3000];
    char *p = __builtin_alloca((unsigned)n);
    big[0] = p[0] = (char)n;
    sink(big[0] + p[0]);
    return __builtin_return_address(0);
}

int main(void)
{
    void *a, *b, *c, *d;
    sink = nothing;
    probe(1);
    printf("%d %d\n", seen[0] == seen[1], seen[1] == seen[2]);
    a = after_a_call(1);
here:
    b = leaf();
    c = variadic(1, 2, 3);
    d = with_frame(40);
    /* each is an address in main, after the one before */
    printf("%d %d %d %d\n", (char *)a < (char *)b, (char *)b < (char *)c, (char *)c < (char *)d,
           (char *)d - (char *)a > 0 && (char *)d - (char *)a < 400);
    printf("%d\n", seen[0] != a && seen[0] != 0);
    if (0) goto here;
    return 0;
}
