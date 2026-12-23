/* Bit-field layout and access. */
#include <stdio.h>
#include <string.h>

struct a { unsigned x : 3; int y : 5; unsigned z : 24; };
struct b { int a : 1; unsigned b : 1; signed char c : 3; short d : 9; unsigned long long e : 40; };
struct c { char p; int q : 4; int : 0; int r : 7; };
struct d { char p; int : 9; char q; };
struct e { unsigned a : 31; unsigned b : 2; unsigned c : 32; };
struct f { _Bool t : 1; unsigned char u : 7; unsigned v : 12; };
struct g { long long w : 33; int x : 20; char y; };
union h { unsigned all; struct { unsigned lo : 4, mid : 8, hi : 20; } f; };
struct i { char c; short : 0; char d; };
struct j { char c; unsigned long long : 0; };
struct k { short s : 3; };
struct l { char a; int b : 17; int c : 17; };

#define DUMP(v) do { unsigned char *p_ = (unsigned char *)&(v); unsigned n_; \
    printf("%-3s %2u:", #v, (unsigned)sizeof(v)); \
    for (n_ = 0; n_ < sizeof(v); n_++) printf(" %02x", p_[n_]); printf("\n"); } while (0)

struct a ga = {5, -3, 0xabcdef};
struct b gb = {-1, 1, -2, 200, 0x123456789aull};
static struct g gg = {-5, 1000, 'z'};

int main(void)
{
    struct a a; struct b b; struct c c; struct d d; struct e e; struct f f; struct g g; union h h;
    struct i i; struct j j; struct k k; struct l l;
    int n;

    printf("%u %u %u %u %u\n", (unsigned)sizeof i, (unsigned)sizeof j, (unsigned)sizeof k, (unsigned)sizeof l,
           (unsigned)sizeof d);
    DUMP(ga); DUMP(gb); DUMP(gg);
    printf("%d %d %x | %d %u %d %d %llx | %lld %d %c\n", ga.x, ga.y, ga.z, gb.a, gb.b, gb.c, gb.d,
           (unsigned long long)gb.e, (long long)gg.w, gg.x, gg.y);
    memset(&a, 0, sizeof a); memset(&b, 0, sizeof b); memset(&c, 0, sizeof c); memset(&d, 0, sizeof d);
    memset(&e, 0, sizeof e); memset(&f, 0, sizeof f); memset(&g, 0, sizeof g); memset(&l, 0, sizeof l);
    a.x = 7; a.y = 15; a.z = 1; DUMP(a);
    printf("%d %d %d\n", a.x = 9, a.y = 17, a.z);
    a.x++; a.y -= 3; a.z <<= 3; DUMP(a); printf("%d %d %d\n", a.x--, ++a.y, a.z |= 5); DUMP(a);
    b.a = 1; b.b = 3; b.c = 7; b.d = -200; b.e = 0xffeeddccbbull; DUMP(b);
    printf("%d %d %d %d %llx\n", b.a, b.b, b.c, b.d, (unsigned long long)b.e);
    b.e += 0x100000000ull; b.e >>= 4; printf("%llx\n", (unsigned long long)b.e);
    c.p = 1; c.q = -8; c.r = 63; DUMP(c); printf("%d %d\n", c.q, c.r);
    d.p = 1; d.q = 2; DUMP(d);
    e.a = 0x7fffffff; e.b = 2; e.c = 0x80000001; DUMP(e); printf("%u %u %u\n", e.a, e.b, e.c);
    f.t = 5; f.u = 100; f.v = 0xfff; DUMP(f); printf("%d %d %d\n", f.t, f.u, f.v);
    f.t = 0; f.v ^= 0xf0f; printf("%d %d %x\n", f.t, f.u, f.v);
    g.w = -4294967296ll; g.x = -1; g.y = 9; DUMP(g); printf("%lld %d %d\n", (long long)g.w, g.x, g.y);
    h.all = 0xdeadbeef; printf("%x %x %x\n", h.f.lo, h.f.mid, h.f.hi); h.f.mid = 0; printf("%x\n", h.all);
    l.a = 1; l.b = -1; l.c = 1; DUMP(l); printf("%d %d\n", l.b, l.c);
    n = a.x - 100; printf("%d %d %d\n", n, a.x - 8 < 0, e.a - 0x7fffffff > 0);
    k.s = 3; k.s = k.s + 2; printf("%d\n", k.s);
    return 0;
}
