/* Memory the optimiser reasons about: forwarding, dead stores, slots split into
 * registers, and everything that may alias them. */
#include <stdio.h>
#include <string.h>

typedef unsigned char u8;
typedef unsigned int u32;

int global, other;
int *volatile wild = &global;
static void clobber(void) { *wild += 1; }
void (*volatile hidden)(void) = clobber;

static int through_pointer(int *p, int *q) { *p = 1; *q = 2; return *p; }
static int through_char(int *p, u8 *q) { *p = 0x01020304; q[1] = 0xff; return *p; }
static int across_call(void) { global = 5; hidden(); return global; }
static int partial(void) { u32 x = 0x11223344; ((u8 *)&x)[2] = 0; return (int)(x + *(unsigned short *)&x); }
static int part_of_store(void) { union { u32 w; u8 b[4]; signed char s[4]; short h[2]; } u; u.w = 0x80f07fffu;
    return u.b[0] + u.s[3] * 2 + u.h[0] * 3 + u.h[1] * 5; }
static int overlap(char *p) { memcpy(p, "abcdefgh", 8); memmove(p + 2, p, 6); return p[2] * 256 + p[7]; }

static int kept_store(int n)            /* the first store is seen when n is 0 */
{
    int a[4], i;
    a[0] = 42;
    for (i = 0; i < n; i++)
        a[0] = i;
    return a[0];
}

static int variable_index(int i, int j)
{
    int a[4];
    a[0] = 1; a[1] = 2; a[2] = 3; a[3] = 4;
    a[i] = 10;
    a[j] += 5;
    return a[0] * 1000 + a[1] * 100 + a[2] * 10 + a[3];
}

struct s { signed char c; short h; int w; long long l; struct { u8 x, y; } in[2]; };

static int fields(int k)
{
    struct s a, b;
    memset(&a, 0, sizeof a);
    a.c = (signed char)k;
    a.h = (short)(k * 300);
    a.w = k * 70000;
    a.l = (long long)a.w * a.h;
    a.in[1].y = (u8)k;
    b = a;
    a.w = 0;
    b.in[0] = b.in[1];
    return b.c + b.h + b.w + (int)(b.l >> 8) + b.in[0].y + b.in[1].x + a.w;
}

static int escapes(int k)               /* the address leaves after the first store */
{
    int x = k, y;
    int *save = wild;
    y = x + 1;
    wild = &x;
    hidden();
    hidden();
    wild = save;
    return x * 100 + y;
}

static int loop_and_alias(int *a, const int *n) /* a[i] may be *n */
{
    int i;
    for (i = 0; i < *n; i++)
        a[i] = 3;
    return i;
}

static int pointer_phi(int c)
{
    int x = 1, y = 2, *p = c ? &x : &y;
    *p = 9;
    return x * 10 + y;
}

static int returned_part(int c)
{
    struct { int a[3]; } t, *p = &t;
    p->a[0] = 1; p->a[1] = 2; p->a[2] = 3;
    if (c)
        p->a[1] = 7;
    return *(&p->a[0] + 1) + *(int *)((char *)p + 8);
}

static volatile int device;
static int volatiles(void) { int s = 0; device = 1; device = 2; s += device; s += device; return s; }

struct node { struct node *next; int v; };
static int list(void)
{
    struct node a, b, c, *p, *prev = NULL;
    int s = 0;
    a.v = 1; a.next = &b; b.v = 2; b.next = &c; c.v = 3; c.next = NULL;
    for (p = &a; p; ) { struct node *n = p->next; p->next = prev; prev = p; p = n; }
    for (p = prev; p; p = p->next)
        s = s * 10 + p->v;
    return s;
}

static int uninitialised_path(int c) { int x; if (c) x = 5; return c ? x : 6; }
static int small_types(u8 *p, signed char *q) { *p = 200; *q = -56; return *p + *q; }
static int last_wins(void) { global = 1; global = 2; other = global; global = 3; return other * 10 + global; }

static int copies(void)
{
    static const char src[23] = "twenty-two characters!";
    char d[32], e[32];
    int i, n = 0;
    memset(d, '.', sizeof d);
    memcpy(d + 1, src, 13);
    memcpy(e, d, 32);
    memset(e + 3, 0, 5);
    for (i = 0; i < 32; i++)
        n = n * 5 + d[i] * 3 + e[i];
    return n;
}

/* Elements of packed arrays are not aligned, whatever their type says. */
struct __attribute__((packed)) rec { u8 tag; int v[3]; struct { short a; int b; } __attribute__((packed)) r[2]; };
static int packed(struct rec *p, int i, int j)
{
    int k, s = 0;
    p->v[i] = 0x01020304;
    p->v[j] += p->v[i];
    p->r[j].b = 77;
    for (k = 0; k < 3; k++)
        s = s * 3 + p->v[k];
    return s + p->r[1].b + *(p->v + i);
}

int main(void)
{
    static struct rec rec[2];
    int x = 0, y = 0, v[8];
    char buf[16] = "";

    printf("%d %d\n", through_pointer(&x, &x), through_pointer(&y, &x));
    printf("%08x %d %d\n", (u32)through_char(&x, (u8 *)&x), across_call(), partial());
    printf("%d %d %.8s\n", part_of_store(), overlap(buf), buf);
    printf("%d %d %d %d\n", kept_store(0), kept_store(3), variable_index(1, 1), variable_index(3, 0));
    printf("%d %d %d\n", fields(3), fields(-100), escapes(4));
    v[0] = 5; v[1] = 5; v[2] = 5; v[3] = 5; v[4] = 5; v[5] = 5; v[6] = 5; v[7] = 5;
    printf("%d", loop_and_alias(v, &v[2]));
    printf(" %d %d\n", v[3], v[2]);
    printf("%d %d %d %d\n", pointer_phi(0), pointer_phi(1), returned_part(0), returned_part(1));
    printf("%d %d %d %d\n", volatiles(), list(), uninitialised_path(0), uninitialised_path(1));
    printf("%d %d\n", packed(&rec[0], 0, 1), packed(&rec[1], 2, 0));
    printf("%d %d %d\n", small_types((u8 *)buf, (signed char *)buf), last_wins(), copies());
    return 0;
}
