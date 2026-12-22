/* Writes vectors.h: inputs and the results of the host build of this library
 * (which host_test compares with the host libm). The target build must give
 * the same bits. */
#include <stdio.h>

#define N2D_M(name) n2d_##name
#include "n2d_math.h"
#include "ops.h"

static vbits state = 0x853C49E6748FEA9BULL;

static vbits rnd(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

/* a double with a sign, an exponent in [-span, span] and random digits */
static double around(int span)
{
    union { vbits u; double f; } x;
    int e = (int)(rnd() % (vbits)(2 * span + 1)) - span;

    x.u = (rnd() & 0x800FFFFFFFFFFFFFULL) | (vbits)(1023 + e) << 52;
    return x.f;
}

static const double fixed[] = {
    0.0, -0.0, 1.0, -1.0, 0.5, -0.5, 1e300 * 1e300, -1e300 * 1e300,
    0x1p31, -0x1p31, 0x1.fffffffp30, -0x1.00000001p31, 1e22, 0x1p-1074,
    709.0, -744.0
};
#define NFIXED ((int)(sizeof fixed / sizeof fixed[0]))

static vbits operand(int flt, int i)
{
    double v;
    int k = i % 8;

    if (k == 0)
        v = fixed[rnd() % NFIXED];
    else if (k == 1)
        return flt ? rnd() & 0xFFFFFFFFu : rnd();
    else if (k < 4)
        v = around(2);
    else if (k < 6)
        v = around(10);
    else
        v = around(flt ? 120 : 1000);
    return flt ? r_f((float)v) : r_d(v);
}

int main(void)
{
    int op, i;
    int total = 0;

    for (op = 0; op < NOPS; op++) {
        int n = ops[op].flt ? 6 : 24;
        for (i = 0; i < n; i++, total++) {
            vbits a = operand(ops[op].flt, i);
            vbits b = operand(ops[op].flt, ops[op].two ? i + 2 : i + 1);
            printf("{%d, 0x%llxULL, 0x%llxULL, 0x%llxULL},\n", op, a, b, ops[op].fn(a, b));
        }
    }
    fprintf(stderr, "gen_vectors: %d vectors over %d functions\n", total, NOPS);
    return 0;
}
