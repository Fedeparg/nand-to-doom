/* _Complex arithmetic, conversions, calls, initialisers. */
#include <stdarg.h>
#include <stdio.h>

typedef double _Complex dc;
typedef float _Complex fc;
#define I (__extension__ 1.0iF)
#define SHOW(z) do { dc z_ = (z); printf("%-22s %g %g\n", #z, __real__ z_, __imag__ z_); } while (0)

static dc gz = 1 + 2 * I, garr[3] = {1, 2.5 * I, -3 - I};
static fc gf = -1.5f;
struct s { char c; fc f; dc d; } gs = {1, 2 + I, 3 - I};
static const dc konst = {4};
static dc quot = (1 + 2.0i) / (2 - 3.0i), prod = (1 + 2.0i) * (2 - 3.0i), rq = 3 / (4 + 1.0i);
static int size1 = sizeof(gz * gz), size2 = sizeof(gz / gf), truth = !(2.0i);

static dc add(dc a, fc b) { return a + b; }
static fc swap(fc z) { fc r; __real__ r = __imag__ z; __imag__ r = __real__ z; return r; }
static dc many(int a, fc b, double c, dc d, fc e, int f) { return a + b * c + d - e * f; }
static double re(dc z) { return __real__ z; }
static dc va(int n, ...)
{
    va_list ap; dc s = 0;
    va_start(ap, n);
    while (n--) { s += va_arg(ap, dc); s -= va_arg(ap, fc); }
    va_end(ap);
    return s;
}
static int count;
static dc *next(void) { count++; return &garr[1]; }

int main(void)
{
    dc z = 3 + 4 * I, w = {1}, *p = &z;
    fc f = 1.5f - 2.0f * I;
    float x = 2;
    int i = 7;
    dc arr[2] = {z, [1] = f};

    SHOW(gz); SHOW(garr[1]); SHOW(garr[2]); SHOW(gf); SHOW(gs.f); SHOW(gs.d); SHOW(konst);
    SHOW(quot); SHOW(prod); SHOW(rq); printf("%d %d %d\n", size1, size2, truth);
    SHOW(z + w); SHOW(z - f); SHOW(z * f); SHOW(z / f); SHOW(f / x); SHOW(x / f); SHOW(i * z); SHOW(1 / z);
    SHOW(-z); SHOW(~z); SHOW(+f); SHOW(z * z / z); SHOW((fc)z); SHOW((dc)i); SHOW((1 + I) / (1e200 + 1e200 * I));
    SHOW(add(z, f)); SHOW(swap(f)); SHOW(many(1, f, 2, z, f, 3)); SHOW(re(z)); SHOW(va(2, z, f, w, f));
    z += 1; SHOW(z); z *= I; SHOW(z); z -= f; SHOW(z); z /= 2; SHOW(z); f = z; SHOW(f); *p = 5; SHOW(z);
    SHOW(z++); SHOW(++z); SHOW(z--); SHOW(z); *next() += I; SHOW(garr[1]); printf("%d\n", count);
    __imag__ z = 9; __real__ z++; SHOW(z); SHOW(arr[1]); SHOW(i ? z : 1); SHOW((0, z)); x = z; printf("%g\n", x);
    x *= 1 + I; printf("%g\n", x); i = z; printf("%d %g %g\n", i, (double)z, __imag__ 5.0);
    printf("%d %d %d %d %d\n", z == z, z != w, w == 1, 1 + 0 * I == w, z == 0);
    printf("%d %d %d %d\n", !z, z && 1, (_Bool)(0 * I), (0 + I) ? 2 : 3);
    printf("%d %d %d %d\n", (int)sizeof z, (int)sizeof f, (int)sizeof gs, (int)_Alignof(dc));
    if (z) puts("true"); while (z) { z = 0; }
    { __complex__ int c = 3 + 4i, d = 1 - 2i; c = c * d; printf("%d %d\n", __real__ c, __imag__ c); c /= d; printf("%d %d\n", __real__ c, __imag__ c); }
    {
        static int v[][4] = {{100, 7, 3, 2}, {-55, 31, 2, -9}, {7, -80, -5, 5}, {9, 0, 0, 4}, {1000, 999, -17, 1}};
        int k;
        for (k = 0; k < 5; k++) {
            __complex__ int a, b, q;
            __complex__ unsigned ua, ub, uq;
            __real__ a = v[k][0]; __imag__ a = v[k][1]; __real__ b = v[k][2]; __imag__ b = v[k][3];
            q = a / b; printf("%d %d ", __real__ q, __imag__ q);
            q = v[k][0] / b; printf("%d %d ", __real__ q, __imag__ q);
            ua = a; ub = b; uq = ua / ub; printf("%u %u\n", __real__ uq, __imag__ uq);
        }
    }
    { dc t = 2.0i; printf("%d %g %d\n", 'a', __imag__ t, 'a' == 97); }
    return 0;
}
