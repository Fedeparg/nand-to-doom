/* mem2reg asked for the instruction that defines a value stored into a char or short variable (is it
 * a parameter of that type?) in a table made before it placed its phis. A stored phi was looked up past
 * the end of the table: with more phis than values before them, in what followed it in memory, and the
 * compiler crashed at -O1 and -O2. Here 30 variables rotate inside 40 nested loops, each with a header
 * of its own: 1200 phis after about 900 values. */
#include <stdio.h>

static unsigned g, h;

#define OPEN do { h++;
#define OPEN10 OPEN OPEN OPEN OPEN OPEN OPEN OPEN OPEN OPEN OPEN
#define CLOSE(k) } while (g++ % (k) == 1u);
#define CLOSE10(k) CLOSE(k) CLOSE(k + 1u) CLOSE(k + 2u) CLOSE(k + 3u) CLOSE(k + 4u) \
                   CLOSE(k + 5u) CLOSE(k + 6u) CLOSE(k + 7u) CLOSE(k + 8u) CLOSE(k + 9u)

static int f(int x)
{
    signed char a0 = (signed char)(x + 0), a1 = (signed char)(x + 7), a2 = (signed char)(x + 14),
        a3 = (signed char)(x + 21), a4 = (signed char)(x + 28), a5 = (signed char)(x + 35),
        a6 = (signed char)(x + 42), a7 = (signed char)(x + 49), a8 = (signed char)(x + 56),
        a9 = (signed char)(x + 63), a10 = (signed char)(x + 70), a11 = (signed char)(x + 77),
        a12 = (signed char)(x + 84), a13 = (signed char)(x + 91), a14 = (signed char)(x + 98),
        a15 = (signed char)(x + 105), a16 = (signed char)(x + 112), a17 = (signed char)(x + 119),
        a18 = (signed char)(x + 126), a19 = (signed char)(x + 133), a20 = (signed char)(x + 140),
        a21 = (signed char)(x + 147), a22 = (signed char)(x + 154), a23 = (signed char)(x + 161),
        a24 = (signed char)(x + 168), a25 = (signed char)(x + 175), a26 = (signed char)(x + 182),
        a27 = (signed char)(x + 189), a28 = (signed char)(x + 196), a29 = (signed char)(x + 203), t;

    OPEN10 OPEN10 OPEN10 OPEN10
    t = a0; a0 = a1; a1 = a2; a2 = a3; a3 = a4; a4 = a5; a5 = a6; a6 = a7; a7 = a8; a8 = a9; a9 = a10;
    a10 = a11; a11 = a12; a12 = a13; a13 = a14; a14 = a15; a15 = a16; a16 = a17; a17 = a18; a18 = a19;
    a19 = a20; a20 = a21; a21 = a22; a22 = a23; a23 = a24; a24 = a25; a25 = a26; a26 = a27; a27 = a28;
    a28 = a29; a29 = t;
    CLOSE10(3u) CLOSE10(13u) CLOSE10(23u) CLOSE10(33u)
    return a0 * 1 + a1 * 2 + a2 * 3 + a3 * 4 + a4 * 5 + a5 * 6 + a6 * 7 + a7 * 8 + a8 * 9 + a9 * 10 + a10 * 11 +
        a11 * 12 + a12 * 13 + a13 * 14 + a14 * 15 + a15 * 16 + a16 * 17 + a17 * 18 + a18 * 19 + a19 * 20 +
        a20 * 21 + a21 * 22 + a22 * 23 + a23 * 24 + a24 * 25 + a25 * 26 + a26 * 27 + a27 * 28 + a28 * 29 +
        a29 * 30;
}

int main(void)
{
    volatile int x = 100;
    int r = f(x);

    printf("%d %u %u\n", r, g, h);
    r = f(x + 60);
    printf("%d %u %u\n", r, g, h);
    return 0;
}
