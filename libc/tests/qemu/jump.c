#include <setjmp.h>
#include "check.h"

static jmp_buf env;

static void dive(int depth, int val)
{
    volatile char pad[64];

    pad[depth % 64] = (char)depth;
    /* written so that GCC, which cannot know longjmp never returns, does not
     * take this for unbounded recursion */
    if (depth > 0)
        dive(depth - 1, val);
    else
        longjmp(env, val);
    CHECK(pad[depth % 64] == (char)depth);
}

int main(void)
{
    /* enough live values to occupy the callee-saved registers */
    int a = 1, b = 2, c = 3, d = 4, e = 5, f = 6, g = 7, h = 8, i = 9, j = 10, k = 11, l = 12;
    volatile int rounds = 0;
    int r;

    r = setjmp(env);
    if (rounds == 0) {
        CHECK(r == 0);
    } else if (rounds == 1) {
        CHECK(r == 42);
    } else {
        CHECK(r == 1);      /* longjmp(env, 0) */
    }
    CHECK(a + b + c + d + e + f + g + h + i + j + k + l == 78);
    if (rounds < 2) {
        rounds++;
        dive(20, rounds == 1 ? 42 : 0);
    }
    printf("%s\n", failures ? "jump bad" : "jump ok");
    return failures != 0;
}
