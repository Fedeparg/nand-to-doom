/* The value of an assignment to a bit-field, of a compound assignment, of ++ and -- and
 * of a comma expression that ends in a bit-field is promoted as the bit-field is: an
 * unsigned field narrower than int becomes int. Ours kept the declared type, so that
 * '(s.b = 7) - 8' was a large unsigned number and 'printf("%d", s.g++)' with a
 * 'long long g : 20' passed 64 bits where GCC passes an int. */
#include <stdio.h>
#include <string.h>

struct bf {
    unsigned b : 3; unsigned t : 1; unsigned d : 31; unsigned e : 32; int a : 3;
    long long g : 20; unsigned long long h : 20; long long i : 40; unsigned long long j : 40;
    _Bool l : 1; unsigned short p : 16;
};

#define T(e) printf(" %d", (int)(e))      /* one at a time: each changes s or v */

int main(void)
{
    struct bf s;
    volatile struct bf v;
    volatile int seven = 7;

    memset(&s, 0, sizeof s);
    memset((void *)&v, 0, sizeof v);
    T((s.b = 7) - 8 < 0); T((v.b = seven) - 8 < 0); T(s.t-- - 2 < 0); T(v.t++ - 2 < 0); printf("\n");
    T(-1 < (s.b += 1)); T(-1 < ++s.b); T(-1 < (0, s.b)); T(-1 < s.b++); printf("\n");
    T(-1 < (v.b -= 1)); T(-1 < --v.b); T(-1 < (seven, v.b)); T(-1 < v.b--); printf("\n");
    T(-1 < (s.d = 5)); T(-1 < (s.e = 5)); T(-1 < s.d++); T(-1 < s.e++); printf("\n");
    T(-1 < (s.p = 65535)); T(-1 < (s.l = 1)); T(-1 < (s.p |= 1, s.p)); printf("\n");
    T(sizeof(+(s.g = 1))); T(sizeof((s.g = 1) + 0)); T(sizeof(+(s.h += 1))); T(sizeof(+(s.i = 1)));
    T(sizeof(+s.g++)); T(sizeof(+--s.h)); T(sizeof(+(0, s.g))); T(sizeof(+(0, s.i))); printf("\n");
    printf("%d %d %d\n", s.g = -5, s.h++, 77);                  /* each an int among the variable arguments */
    printf("%d %d %d\n", v.g -= seven, ++v.h, 78);
    printf("%d %d %d\n", (seven, v.g), (0, v.h), 79);
    T((s.j = 0xffffffffffull) + 1 == 0); T(-1 < (s.j = 3)); T(-1 < (s.i = 3)); T(sizeof(+(s.j |= 1))); printf("\n");      /* 40 bits */
    T(s.b); T(s.t); T(v.b); T(v.t); T(s.d); T(s.e); T(s.p); T(s.g); T(s.h); T(v.g); T(v.h); T(s.j); printf("\n");
    return 0;
}
