/* Review finding 2: mem2reg took any parameter stored into a narrow variable for a
 * value the caller had already extended, although only parameters whose own type is
 * that narrow type are (here an int is stored into a char after the cast was dropped). */
#include <stdio.h>

volatile int vz;

static int p1(int v) { signed char c = (signed char)v; unsigned char *up = (unsigned char *)&c; return *up * 1000 + c; }
static int p2(int v) { short s = (short)v; unsigned short *up = (unsigned short *)&s; return *up + s; }
static int p3(int v) { unsigned char c = (unsigned char)v; signed char *sp = (signed char *)&c; return *sp * 1000 + c; }
static int p4(unsigned v) { unsigned short s = (unsigned short)v; short *sp = (short *)&s; return *sp + s; }
static int p5(int v) { signed char c = (signed char)v; return c; }
static int p6(int v) { signed char c; c = (signed char)v; if (vz) c++; return c * 2; }
static int p7(long long v) { short s = (short)v; if (vz) s = 0; return s; }
static int p8(signed char c, short s, unsigned char uc, unsigned short us) { return c + s * 3 + uc * 5 + us * 7; }
static int p9(short s) { signed char c = (signed char)s; if (vz) c = 1; return c; }
static int p10(unsigned short s) { short t = (short)s; if (vz) t = 1; return t; }
static int p11(unsigned char s) { signed char t = (signed char)s; if (vz) t = 1; return t; }
static int p12(signed char s) { unsigned char t = (unsigned char)s; unsigned short u = (unsigned short)s; if (vz) t = 1; return t + u; }

int main(void)
{
    static const int v[] = {0, 1, -1, 127, 128, 255, 256, 0x7fff, 0x8000, 0xffff, 0x10000, 0x12345678, -129, -32769};
    unsigned k;

    for (k = 0; k < sizeof v / sizeof v[0]; k++) {
        int a = v[k] + vz;
        printf("%d: %d %d %d %d %d %d %d\n", a, p1(a), p2(a), p3(a), p4((unsigned)a), p5(a), p6(a),
               p7((long long)a * 65537));
        printf(" %d %d %d %d %d\n", p8((signed char)a, (short)a, (unsigned char)a, (unsigned short)a),
               p9((short)a), p10((unsigned short)a), p11((unsigned char)a), p12((signed char)a));
    }
    return 0;
}
