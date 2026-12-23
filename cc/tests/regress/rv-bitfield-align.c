/* Review finding 10: the alignment a bit-field gives its record differed from GCC's.
 * A bit-field without a name only takes space (ours raised the record's alignment to
 * that of its type: struct a1 was 8 bytes, GCC's is 2), and under #pragma pack(N) a
 * bit-field marked packed still gives the record the alignment of its type up to N
 * (ours gave 1). And a bit-field that an aligned attribute moved may still not lie
 * across two units of its type: ours stayed there, in a unit of 16 bytes that nothing
 * can load, and the compiler crashed on the first access (struct f1 to f5). */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

struct a1 { char c; long long : 8; };
struct a2 { char c; int : 9; char q; };
struct a3 { char c; int : 0; char q; };
struct a4 { char c; long long : 0; char q; };
struct a5 { char c; long long : 8 __attribute__((aligned(4))); char q; };
struct a6 { char c; short : 3; int x : 3; };
struct a7 { char c; long long : 40; char q; };
struct a8 { char c; char d : 3; int : 0; short e : 2; };
union u1 { char c; int : 9; };
union u2 { char c; int x : 9; long long : 40; };
#pragma pack(push, 2)
struct b1 { char c; int : 9; char q; };
struct b2 { char c; int : 0; char q; };
struct b3 { char c; long long : 0; char q; } __attribute__((packed));
struct b4 { char c; int x : 3; int : 0; char q; };
struct b5 { int x : 3; char c; } __attribute__((packed));
struct b6 { char c; int x : 3 __attribute__((packed)); int y : 30 __attribute__((packed)); };
#pragma pack(pop)
#pragma pack(push, 4)
struct c1 { unsigned long long x : 8; short y : 2; signed char z : 8; } __attribute__((packed));
struct c2 { int x : 16 __attribute__((packed)); char c; } __attribute__((packed, aligned(2)));
struct c3 { long long x : 8 __attribute__((packed)); char c; };
struct c4 { long long x : 8; char c; } __attribute__((packed));
struct c5 { long long : 8; char c; } __attribute__((packed));
struct c6 { short x : 3; char c; } __attribute__((packed));
#pragma pack(pop)
#pragma pack(push, 1)
struct d1 { int x : 3; char c; } __attribute__((packed));
#pragma pack(pop)
struct e1 { long long x : 8; char c; } __attribute__((packed));
struct e2 { long long x : 8 __attribute__((packed)); char c; };
struct e3 { char c; int x : 3 __attribute__((aligned(2))); char q; };
struct e4 { char c; int x : 3 __attribute__((aligned(8))); char q; } __attribute__((packed));

struct f1 { char c; int x : 20; long long y : 40 __attribute__((aligned(1))); char q; };
struct f2 { char c[5]; int y : 30 __attribute__((aligned(1))); char q; };
struct f3 { char c[7]; short y : 12 __attribute__((aligned(1))); char q; };
struct f4 { int a : 30; long long y : 40 __attribute__((aligned(4))); char q; };
struct f5 { char c[6]; long long y : 60 __attribute__((aligned(2))); char q; };

/* as members and in arrays: the difference moves what follows */
struct outer { char a; struct a1 m1; char b; struct a7 m7; char c; struct c1 n1; char d; union u1 v1; char e; };
static struct a1 arr1[3];
static struct c4 arr4[3];

#define S(T) do { struct { char c_; T t_; } w_; \
    printf(#T ": size %u align %u, in a struct at %u", (unsigned)sizeof(T), (unsigned)__alignof__(T), \
           (unsigned)((char *)&w_.t_ - (char *)&w_)); } while (0)
#define P(T, m) do { S(T); printf(", " #m " at %u\n", (unsigned)offsetof(T, m)); } while (0)

#define F(T) do { T v_; unsigned k_; memset(&v_, 0, sizeof v_); v_.y = -1; v_.q = 0x11; P(T, q); \
    for (k_ = 0; k_ < sizeof v_; k_++) printf(" %02x", ((unsigned char *)&v_)[k_]); \
    printf(" %d\n", (int)(v_.y + 1 == 0)); } while (0)

int main(void)
{
    struct outer o;
    struct c1 v;
    unsigned char raw[sizeof(struct c1)];
    unsigned k;

    P(struct a1, c); P(struct a2, q); P(struct a3, q); P(struct a4, q); P(struct a5, q); P(struct a6, c);
    P(struct a7, q); P(struct a8, c); P(union u1, c); P(union u2, c);
    P(struct b1, q); P(struct b2, q); P(struct b3, q); P(struct b4, q); P(struct b5, c); P(struct b6, c);
    S(struct c1); printf("\n"); P(struct c2, c); P(struct c3, c); P(struct c4, c); P(struct c5, c); P(struct c6, c);
    P(struct d1, c); P(struct e1, c); P(struct e2, c); P(struct e3, q); P(struct e4, q);
    F(struct f1); F(struct f2); F(struct f3); F(struct f4); F(struct f5);
    printf("outer: size %u, %u %u %u %u %u %u %u %u\n", (unsigned)sizeof o, (unsigned)offsetof(struct outer, m1),
           (unsigned)offsetof(struct outer, b), (unsigned)offsetof(struct outer, m7), (unsigned)offsetof(struct outer, c),
           (unsigned)offsetof(struct outer, n1), (unsigned)offsetof(struct outer, d), (unsigned)offsetof(struct outer, v1),
           (unsigned)offsetof(struct outer, e));
    printf("strides %u %u\n", (unsigned)((char *)&arr1[1] - (char *)&arr1[0]), (unsigned)((char *)&arr4[1] - (char *)&arr4[0]));
    memset(&v, 0, sizeof v);
    v.x = 0xa5;
    v.y = -2;
    v.z = 0x5a;
    memcpy(raw, &v, sizeof v);
    for (k = 0; k < 3; k++)                     /* the fourth byte is padding */
        printf("%02x ", raw[k]);
    printf("\n");
    return 0;
}
