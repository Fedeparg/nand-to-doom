/* A bit-field at the end of a packed record whose size is not a power of two was read and
 * written through a unit of 4 or 8 bytes that reached past the end of the record, into
 * whatever object lies next. The optimiser rightly takes two objects as apart: after
 * 'a.f = 1; b = 7; a.f = 2;' the second store reused the bytes it had loaded for the
 * first one and put the old value of b back. Accesses now stay inside the record.
 * (The records have initialisers so that they lie in .data right before their neighbours,
 * which are volatile so that what is printed is what memory holds.) */
#include <stdio.h>
#include <string.h>

struct __attribute__((packed)) p3 { int f : 20; };              /* 3 bytes */
struct __attribute__((packed)) p5 { char c; int f : 30; };      /* 5 bytes */
struct __attribute__((packed)) p6 { char c; long long f : 33; };        /* 6 bytes */
struct __attribute__((packed)) p7 { short s; long long f : 37; };       /* 7 bytes */
struct __attribute__((packed)) p9 { char c[5]; unsigned f : 27; };      /* 9 bytes */
struct __attribute__((packed)) u3 { unsigned f : 24; };         /* 3 bytes, all of them the field */
struct __attribute__((packed)) m3 { unsigned a : 3; signed b : 13; unsigned c : 7; };

static struct p3 g3 = { 3 }; static volatile unsigned char n3 = 0x11, n3b = 0x12, n3c = 0x13, n3d = 0x14;
static struct p5 g5 = { 1, 5 }; static volatile unsigned char n5 = 0x21, n5b = 0x22, n5c = 0x23, n5d = 0x24;
static struct p6 g6 = { 1, 6 }; static volatile unsigned char n6 = 0x31, n6b = 0x32, n6c = 0x33, n6d = 0x34;
static struct p7 g7 = { 1, 7 }; static volatile unsigned char n7 = 0x41, n7b = 0x42, n7c = 0x43, n7d = 0x44;
static struct p9 g9 = { { 1 }, 9 }; static volatile unsigned char n9 = 0x51, n9b = 0x52, n9c = 0x53, n9d = 0x54;
static struct u3 h3 = { 3 }; static volatile unsigned char o3 = 0x61, o3b = 0x62, o3c = 0x63, o3d = 0x64;
static struct m3 k3 = { 1, 2, 3 }; static volatile unsigned char q3 = 0x71, q3b = 0x72, q3c = 0x73, q3d = 0x74;

#define T(g, n, v1, v2) do { \
    g.f = (v1); n = 0xa1; n##b = 0xa2; n##c = 0xa3; n##d = 0xa4; g.f = (v2); \
    printf(#g ": %lld, after it %02x %02x %02x %02x\n", (long long)g.f, n, n##b, n##c, n##d); } while (0)

struct in_array { struct p3 a[3]; unsigned char end; };
struct pair { struct p6 x; struct p3 y; struct p7 z; unsigned char end; };

static void bytes(const char *name, const void *p, unsigned n)
{
    unsigned i;
    printf("%s:", name);
    for (i = 0; i < n; i++)
        printf(" %02x", ((const unsigned char *)p)[i]);
    printf("\n");
}

int main(void)
{
    struct in_array r;
    struct pair w;
    volatile int one = 1;
    int i;

    T(g3, n3, 1, -2);
    T(g5, n5, 0x1234567, -0x1234567);
    T(g6, n6, 0x7654321ll, -0xfedcba98ll);
    T(g7, n7, -1, 0xbcdef1234ll);
    T(g9, n9, 0x7ffffff, 0x2a2a2a2);
    T(h3, o3, 0xffffff, 0x123456);
    k3.a = 5; k3.b = -1234; q3 = 0xb1; q3b = 0xb2; q3c = 0xb3; q3d = 0xb4; k3.c = 99; k3.b += 4000;
    printf("k3: %u %d %u, after it %02x %02x %02x %02x\n", (unsigned)k3.a, (int)k3.b, (unsigned)k3.c, q3, q3b, q3c, q3d);
    bytes("g3", &g3, sizeof g3); bytes("g5", &g5, sizeof g5); bytes("g6", &g6, sizeof g6);
    bytes("g7", &g7, sizeof g7); bytes("g9", &g9, sizeof g9); bytes("h3", &h3, sizeof h3); bytes("k3", &k3, sizeof k3);

    memset(&r, 0xee, sizeof r);
    for (i = 0; i < 3; i++)
        r.a[i].f = -(i + 1) * 0x11111 * one;
    r.a[1].f = 7; r.end = 0x5a; r.a[2].f = 9; r.a[2].f += r.a[0].f;
    bytes("r", &r, sizeof r);
    printf("%d %d %d\n", (int)r.a[0].f, (int)r.a[1].f, (int)r.a[2].f);

    memset(&w, 0, sizeof w);
    w.x.f = -1; w.y.f = 0x55555; w.z.f = 0x1234567890ll * one; w.end = 0xc3;
    w.x.f = 0x100000000ll - one; w.y.f = -w.y.f; w.z.f = ~w.z.f;
    bytes("w", &w, sizeof w);
    printf("%lld %d %lld\n", (long long)w.x.f, (int)w.y.f, (long long)w.z.f);
    return 0;
}
