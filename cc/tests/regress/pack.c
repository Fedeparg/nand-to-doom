/* #pragma pack: layout, bit-fields, nesting, interaction with attributes. */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

struct n0 { char a; int b; double c; short d; };
#pragma pack(push)
#pragma pack(1)
struct p1 { char a; int b; double c; short d; };
struct b1 { char a; int b : 5; int c : 29; unsigned d : 7; short e; int : 0; char f; };
union u1 { struct p1 s; long long l; char c; };
struct nest1 { char a; struct n0 n; struct p1 p; };
struct w1 { char a; int b __attribute__((aligned(4))); short c; };
#pragma pack(pop)
struct after { char a; int b; };
#pragma pack(push, 2)
struct p2 { char a; int b; double c; char d; };
struct b2 { char a; int b : 20; int c : 20; long long d : 40; char e; };
#pragma pack(push, tag, 4)
struct p4 { char a; double b; char c; };
struct b4 { short a; int b : 30; int c : 3; unsigned char d : 7; long long e : 33; };
#pragma pack(pop, tag)
struct p2b { char a; long long b; };
#pragma pack()
struct none { char a; long long b; };
# pragma pack(8)
struct p8 { char a; double b; int c : 3, d : 30; };
#pragma pack(pop)
struct last { char a; long long b; int c : 3, d : 30; };

#define DUMP(v) do { unsigned k_; const unsigned char *p_ = (const unsigned char *)&(v); \
    printf("%s %u %u:", #v, (unsigned)sizeof(v), (unsigned)__alignof__(v)); \
    for (k_ = 0; k_ < sizeof(v); k_++) printf(" %02x", p_[k_]); printf("\n"); } while (0)

static struct p1 g1 = {1, 0x11223344, 1.5, -2};
static struct b1 gb1 = {1, -3, 0x5a5a5a5, 77, 0x1234, 9};
static struct b2 gb2 = {1, 0x54321, -5, 0x123456789aLL, 7};
static struct b4 gb4 = {0x1122, 0x15a5a5a5, -2, 0x55, 0x123456789LL};

static struct p1 pass(struct p1 a, struct b1 b, struct p2 c) { a.b += b.c + c.b; a.c *= c.c; return a; }

int main(void)
{
    struct p1 x = g1;
    struct p2 y = {1, 5, 2.0, 3};
    struct b1 b; struct b2 c; struct b4 d; struct p1 arr[3];
    volatile int k = 3;

    DUMP(g1); DUMP(gb1); DUMP(gb2); DUMP(gb4);
    printf("%d %d %d %d\n", (int)sizeof(union u1), (int)sizeof(struct nest1), (int)offsetof(struct nest1, p), (int)sizeof(struct after));
    printf("%d %d %d %d\n", (int)sizeof(struct w1), (int)offsetof(struct w1, b), (int)__alignof__(struct w1), (int)sizeof(struct last));
    printf("%d %d %d %d %d %d\n", (int)sizeof(struct p2), (int)sizeof(struct p4), (int)sizeof(struct p2b), (int)sizeof(struct none), (int)sizeof(struct p8), (int)sizeof(struct n0));
    printf("%d %d %d\n", (int)__alignof__(struct p2), (int)__alignof__(struct p4), (int)__alignof__(struct p8));
    memset(&b, 0, sizeof b); memset(&c, 0, sizeof c); memset(&d, 0, sizeof d);
    b.b = k; b.c = -k; b.d = 99; b.e = k * 1000; b.f = 1; DUMP(b);
    c.b = -k; c.c = k << 15; c.d = -k; c.e = 9; DUMP(c);
    d.a = 7; d.b = -k; d.c = k; d.d = 0x41; d.e = -5; DUMP(d);
    printf("%d %d %u %d %d %lld %d %lld\n", b.b, b.c, b.d, c.b, c.c, (long long)c.d, d.b, (long long)d.e);
    x = pass(x, gb1, y); printf("%x %g %d\n", x.b, x.c, x.d);
    memset(arr, 0, sizeof arr); arr[k - 1] = x; arr[1].b = 5; arr[1].c += k; printf("%d %x %g %g\n", (int)sizeof arr, arr[2].b, arr[2].c, arr[1].c);
    return 0;
}
