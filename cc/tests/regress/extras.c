/* C11 pieces, GNU extensions we accept, and fixed bugs. */
#include <stdarg.h>
#include <stdio.h>

struct w { unsigned long long a : 40; long long b : 35; unsigned long long c : 33; };
struct __attribute__((packed)) pk { char c; int i; short s; long long l; };
struct al { char c; int x __attribute__((aligned(16))); };
struct anon { int k; union { int i; float f; }; struct { short p, q; }; };
_Alignas(16) char al16; _Alignas(double) char al8;
enum e { BIG = 0x80000000u, ONE = 1 };
extern int arr[10];
#define kind(x) _Generic((x), int: "int", unsigned: "unsigned", char *: "char *", const char *: "const char *", \
    double: "double", float: "float", long: "long", unsigned long: "unsigned long", long long: "long long", \
    unsigned char: "unsigned char", char: "char", default: "other")

static int param_effects(int n, int a[n++], int b[][n]) { return n * 100 + (int)sizeof b[0]; }
static int count;
static int *next(void) { static int v[4]; return &v[count++]; }
static int asm_moves(int x) { int y, z = 5; __asm__("" : "=r"(y) : "0"(x)); __asm__ volatile("" : "+r"(z) : : "memory"); return y + z; }
static double va(int n, ...) { va_list ap[2], *p = ap; double d; va_start(ap[0], n); d = va_arg(*p, double); va_end(*p++); return d + (p - ap); }
static int local_extern(void) { extern int arr[]; { extern int arr[]; return sizeof arr; } }
static int cases(int x) { switch (x) { case 1 ... 5: return 1; case 10 ... 1000000: return 2; default: return 0; } }
static struct pk ret_packed(void) { struct pk p = {1, 0x11223344, 5, -6}; return p; }
int arr[10];

int main(void)
{
    struct w w = {1, -1, 0x1ffffffffull};
    struct pk p = ret_packed(), *pp = &p;
    struct anon a = {1, {2}, {3, 4}};
    char c = 'x';
    int i = 3, dim[2][4];

    printf("%llx %llx %lld\n", (unsigned long long)(w.a << 39), (unsigned long long)(w.a - 2), (long long)(w.b * 3));
    printf("%d %d %d %d\n", w.c + 1 == 0, w.a - 2 > 0, w.b < 0, -w.a > 5);
    w.a += 0xffffffffffull; w.c++; w.b--; printf("%d %d %lld\n", (int)w.a, (int)w.c, (long long)w.b);
    printf("%s %s %s %s %s %s %s\n", kind(c), kind(+c), kind("s"), kind((const char *)0), kind(1.0f * 2), kind(sizeof 1), kind(1L));
    printf("%s %s %s %s\n", kind(ONE), kind(BIG), kind('a'), kind(1 ? 1 : 2u));
    printf("%u %u %d %d %lld\n", (unsigned)sizeof p, (unsigned)sizeof(struct al), pp->i, p.s, pp->l);
    pp->i++; pp->l *= 2; pp->s = (short)pp->i; printf("%x %d %lld\n", pp->i, p.s, p.l);
    printf("%d %d %d %d\n", a.i, a.p, a.q, (int)sizeof a);
    printf("%d %d\n", (int)((unsigned long)&al16 % 16), (int)((unsigned long)&al8 % 8));
    printf("%d %d %d\n", param_effects(3, &i, dim), asm_moves(37), local_extern());
    *next() += 5; (*next())++; printf("%d %g\n", count, va(1, 2.5));
    printf("%d %d %d %d\n", cases(3), cases(9), cases(999), cases(1000001));
    printf("%d %d\n", ({ int t = i; t * 2; }), 0 ?: 7);
    printf("%d %d %d\n", __builtin_popcount(255), __builtin_clz(1), __builtin_expect(i, 3));
    { int r; printf("%d %d %d\n", __builtin_add_overflow(0x7fffffff, 1, &r), r, __builtin_mul_overflow(3, 4, &r)); }
    { __extension__ typeof(i) t = 4; printf("%d\n", t + 0b101); }
    return 0;
}
