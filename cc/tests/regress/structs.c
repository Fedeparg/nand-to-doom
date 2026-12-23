/* Layout, copying, passing and returning of structs and unions. */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

struct s1 { char a; };
struct s2 { short a; char b; };
struct s3 { char a[3]; };
struct s4 { int a; };
struct s5 { int a; char b; };
struct s8 { int a, b; };
struct d8 { double d; };
struct l8 { long long l; };
struct f8 { float x, y; };
struct s12 { int a, b, c; };
struct s16 { char c; double d; };
struct big { int v[20]; };
union u8 { double d; int i[2]; char c; };
union u4 { short s; unsigned char c[4]; };
struct nest { char t; struct s5 in; union u8 u; struct { int p, q; }; short tail; };
struct flex { int n; char data[]; };
enum { OFF = offsetof(struct nest, u.i[1]) };
static char off_arr[offsetof(struct nest, in.b)];
static unsigned off_static[] = {offsetof(struct nest, u.c), offsetof(struct flex, data[3]) + 1};
static int off_case(int x) { switch (x) { case offsetof(struct nest, tail): return 1; } return 0; }

static struct s1 f1(struct s1 s) { s.a++; return s; }
static struct s2 f2(struct s2 s) { s.a++; s.b--; return s; }
static struct s3 f3(struct s3 s) { char t = s.a[0]; s.a[0] = s.a[2]; s.a[2] = t; return s; }
static struct s4 f4(struct s4 s) { s.a *= 2; return s; }
static struct s5 f5(struct s5 s) { s.a *= 2; s.b++; return s; }
static struct s8 f8(struct s8 s) { int t = s.a; s.a = s.b; s.b = t; return s; }
static struct d8 fd8(struct d8 s) { s.d *= 1.5; return s; }
static struct l8 fl8(struct l8 s) { s.l = -s.l; return s; }
static struct f8 ff8(struct f8 s) { float t = s.x; s.x = s.y; s.y = t; return s; }
static struct s12 f12(struct s12 s) { s.a += s.c; return s; }
static struct s16 f16(struct s16 s) { s.d += s.c; return s; }
static struct big fbig(struct big b, int k) { int i; for (i = 0; i < 20; i++) b.v[i] *= k; return b; }
static union u8 fu8(union u8 u) { u.i[0]++; return u; }

static int many(int a, struct s8 b, struct d8 c, int d, struct s5 e, struct s12 f, long long g, struct s8 h,
                char i, struct s2 j)
{
    printf("%d %d %d %g %d %d %d %d %d %d %lld %d %d %d %d %d\n", a, b.a, b.b, c.d, d, e.a, e.b, f.a, f.b,
           f.c, g, h.a, h.b, i, j.a, j.b);
    return a + b.a + h.b;
}

/* a 2-word argument split between a7 and the stack, then aligned ones */
static void split(int a, int b, int c, int d, int e, int f, int g, struct s8 s, double x, int y, long long z)
{
    printf("%d %d %d %d %d %d %d %d %d %g %d %lld\n", a, b, c, d, e, f, g, s.a, s.b, x, y, z);
}

static struct s12 *ptr(struct s12 *p) { return p; }

int main(void)
{
    struct s1 a1 = {'a'};
    struct s2 a2 = {1000, 'b'};
    struct s3 a3 = {{'x', 'y', 'z'}};
    struct s4 a4 = {21};
    struct s5 a5 = {5, 'q'};
    struct s8 a8 = {1, 2};
    struct d8 ad = {2.5};
    struct l8 al = {1234567890123ll};
    struct f8 af = {1.5f, -2};
    struct s12 a12 = {1, 2, 3}, b12, *pp = &a12;
    struct s16 a16 = {4, 0.5};
    struct big bg;
    union u8 u;
    union u4 v;
    struct nest n = {1, {2, 3}, {4.5}, {6, 7}, 8}, n2;
    int i;

    printf("%u %u %u %u %u %u %u %u %u %u\n", (unsigned)sizeof(struct s1), (unsigned)sizeof(struct s2),
           (unsigned)sizeof(struct s3), (unsigned)sizeof(struct s5), (unsigned)sizeof(struct d8),
           (unsigned)sizeof(struct s16), (unsigned)sizeof(union u8), (unsigned)sizeof(union u4),
           (unsigned)sizeof(struct nest), (unsigned)sizeof(struct flex));
    printf("%u %u %u %u %u\n", (unsigned)offsetof(struct nest, in.b), (unsigned)offsetof(struct nest, u),
           (unsigned)offsetof(struct nest, q), (unsigned)offsetof(struct nest, tail),
           (unsigned)offsetof(struct big, v[3]));
    printf("%c %d%c %.3s %d %d%c %d %d\n", f1(a1).a, f2(a2).a, f2(a2).b, f3(a3).a, f4(a4).a, f5(a5).a,
           f5(a5).b, f8(a8).a, f8(f8(a8)).a);
    printf("%g %lld %g %g %d %g\n", fd8(ad).d, fl8(al).l, ff8(af).x, ff8(af).y, f12(a12).a, f16(a16).d);
    for (i = 0; i < 20; i++) bg.v[i] = i;
    bg = fbig(bg, 3);
    printf("%d %d %d\n", bg.v[0], bg.v[19], fbig(bg, 2).v[10]);
    u.d = 1; u = fu8(u); printf("%d %x\n", u.i[0], u.i[1]);
    v.c[0] = 0x34; v.c[1] = 0x12; printf("%x\n", v.s);
    printf("%d\n", many(1, a8, ad, 2, a5, a12, -5, a8, 'c', a2));
    split(1, 2, 3, 4, 5, 6, 7, a8, 1.5, 9, 10);
    b12 = a12; b12.b = 50; a12 = b12; printf("%d %d\n", a12.b, (b12 = f12(a12)).a);
    ptr(pp)->c = 77; (*pp).a = 66; printf("%d %d\n", a12.a, a12.c);
    n2 = n; n2.in = a5; n2.u.i[1] = 3; printf("%d %d %d %g %d %d %d\n", n2.t, n2.in.a, n2.in.b, n.u.d, n2.p, n2.q, n2.tail);
    printf("%d %d %u %u %d %u\n", OFF, (int)sizeof off_arr, off_static[0], off_static[1],
           off_case(offsetof(struct nest, tail)), (unsigned)offsetof(struct big, v[i - 15]));
    pp = i ? &a12 : &b12; b12 = *(i ? pp : &b12); printf("%d\n", (i ? a12 : b12).a);
    printf("%d\n", memcmp(&a12, &b12, sizeof a12));
    return 0;
}
