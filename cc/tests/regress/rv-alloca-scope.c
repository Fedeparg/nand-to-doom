/* In a function that also has variable length arrays, a block from alloca was freed too
 * early: the stack pointer is put back to its level at the last array declaration when a
 * block with arrays ends, at every label and on break and continue, and that level did
 * not include what alloca had taken since. The next array or alloca then reused the
 * memory. (What alloca returns inside a block after an array of that block is still
 * given back with the array, as the GCC manual says it may be; this test does not use
 * such memory after its block.) */
#include <stdio.h>
#include <string.h>

static unsigned sum(const unsigned char *p, int n)
{
    unsigned s = 0;
    int i;
    for (i = 0; i < n; i++)
        s = s * 31u + p[i];
    return s;
}

static unsigned before_a_loop(int n)            /* alloca, then a loop whose body has an array */
{
    unsigned char *p = __builtin_alloca((unsigned)n), *q;
    unsigned s = 0;
    int i, k;
    memset(p, 0x5a, (unsigned)n);
    for (k = 1; k < 4; k++) {
        unsigned char v[n + k];
        q = __builtin_alloca((unsigned)(n * k));
        for (i = 0; i < n + k; i++)
            v[i] = (unsigned char)(i + k);
        memset(q, k, (unsigned)(n * k));
        s = s * 7u + sum(v, n + k) + sum(q, n * k) + sum(p, n);
    }
    return s + sum(p, n);
}

static unsigned at_a_label(int n)               /* array, alloca, then a label passed several times */
{
    unsigned char v[n];
    unsigned char *p = __builtin_alloca((unsigned)n), *q;
    unsigned s = 0;
    int k = 0;
    memset(v, 1, (unsigned)n);
    memset(p, 2, (unsigned)n);
again:
    q = __builtin_alloca((unsigned)n + 8u);
    memset(q, 3 + k, (unsigned)n + 8u);
    s = s * 5u + sum(v, n) + sum(p, n) + sum(q, n + 8);
    if (++k < 3)
        goto again;
    return s;
}

static unsigned in_a_plain_block(int n)         /* alloca in a block without arrays, used after it */
{
    unsigned char v[n];
    unsigned char *p = 0, *q;
    unsigned s = 0;
    int k;
    memset(v, 4, (unsigned)n);
    if (n > 2) {
        p = __builtin_alloca((unsigned)n);
        memset(p, 5, (unsigned)n);
    }
    for (k = 0; k < 3; k++) {
        unsigned char w[n + 1];
        memset(w, 6 + k, (unsigned)n + 1u);
        if (k == 1)
            continue;
        q = __builtin_alloca(16);
        memset(q, 9, 16);
        s += sum(w, n + 1) + sum(q, 16);
        if (k == 2)
            break;
    }
    {
        unsigned char z[n];
        memset(z, 7, (unsigned)n);
        s += sum(z, n);
    }
    return s * 3u + sum(v, n) + (p ? sum(p, n) : 0u);
}

int main(void)
{
    volatile int n = 24;
    printf("%u %u\n", before_a_loop(n), before_a_loop(5));
    printf("%u %u\n", at_a_label(n), at_a_label(3));
    printf("%u %u\n", in_a_plain_block(n), in_a_plain_block(3));
    return 0;
}
