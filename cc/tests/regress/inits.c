/* Initialisers: static and automatic, designators, elision, relocations. */
#include <stdio.h>
#include <string.h>

struct pt { int x, y; };
struct node { const char *name; struct node *next; int v[3]; struct pt p; };
extern struct node n2;
struct node n1 = {"one", &n2, {1, 2}, {.y = 5}};
struct node n2 = {.next = &n1, .name = "two" + 1, .v[1] = 7, 8, .p = {1}};
int a1[] = {1, 2, 3, [10] = 4, 5, [2] = 9};
int a2[3][4] = {{1, 2}, {3}, 4, 5};
int a3[2][2][2] = {1, 2, 3, 4, [1] = {{5}, 6, 7}};
char s1[] = "hello", s2[3] = "abc", s3[10] = {"xy"}, *s4 = "ptr", s5[][4] = {"ab", "cde", {'f'}};
const char *const names[] = {"a", "bb", [4] = "eeeee", 0};
int *pa = &a1[3], *pb = a1 + 2, **ppa = &pa;
int (*fp)(const char *, ...) = printf;
struct { char c; union { int i; char b[4]; } u; short s[]; } fx = {1, {.b = {1, 2, 3, 4}}, {5, 6, 7}};
unsigned long addr = (unsigned long)&a1[1];
int diff = &a1[7] - &a1[2], sz = sizeof a1 / sizeof a1[0];
long long big = 1ll << 40;
double dd[2] = {1, 2}; float ff = 1 / 4.0;
struct pt *lit = &(struct pt){3, 4};
int *lita = (int[]){7, 8, 9};
int wide[] = L"wide";
enum { E0, E5 = 5, E6, EM = -1 } en = E6;
static int zero[100]; int tent; int tent; extern int tent;
union { float f; unsigned u; } fu = {1.0f};

static void show(const int *p, int n) { while (n--) printf("%d ", *p++); printf("\n"); }

static void autos(int k)
{
    int b1[] = {k, k + 1, [5] = k * 2}, b2[2][3] = {{k}, {1, 2, k}};
    struct node m = {"local", 0, {k, [2] = k}, {k}}, *q = &(struct node){.v = {k, k, k}, .p.y = k};
    struct pt p = {k}, arr[3] = {[1] = {1, k}, p}, cp = p;
    char s[8] = "abc", t[] = {'x', k, 0}, e[16] = "";
    int tab[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    const char *nm[] = {"p", "q", "r", "s", "t", "u"};
    int one = {k}; double d[3] = {k, 0.5};
    int over[4] = {1, 2, 3, 4, [1] = k, [0] = 9};
    show(b1, 6); show(b2[0], 6); show(m.v, 3); printf("%s %d %d %d %d %d\n", m.name, m.p.x, m.p.y, q->v[2], q->p.x, q->p.y);
    printf("%d %d %d %d %d %d %d\n", arr[0].x, arr[1].y, arr[2].x, arr[2].y, cp.x, cp.y, one);
    printf("%s %d %d %s %d %g %g %g\n", s, s[7], (int)sizeof t, t, e[15], d[0], d[1], d[2]);
    show(tab, 12); show(over, 4); printf("%s%s\n", nm[0], nm[5]);
}

static int counter(void) { static int n = 10, m; m += n; return n++ + m; }

int main(void)
{
    int i;
    printf("%s %s %d %d %d %d\n", n1.name, n1.next->name, n1.v[1], n1.p.x, n1.p.y, n2.p.x);
    show(n2.v, 3); show(a1, sz); show(a2[0], 12); show(a3[0][0], 8);
    printf("%s %.3s %s %s %s %s %s %d %d\n", s1, s2, s3, s4, s5[0], s5[1], s5[2], (int)sizeof s1, (int)sizeof s5);
    printf("%s %s %d %d\n", names[1], names[4], names[3] == 0, (int)(sizeof names / sizeof *names));
    printf("%d %d %d %d %d %d\n", *pa, *pb, **ppa, addr == (unsigned long)(a1 + 1), diff, sz);
    fp("%d %d %d %d\n", fx.c, fx.u.i, fx.s[0], fx.s[2]);
    printf("%lld %g %g %g %d %d %d %d\n", big, dd[0], dd[1], ff, lit->x, lit->y, lita[2], en);
    show(wide, 5); printf("%d %d %x\n", zero[99], tent, fu.u);
    autos(3); autos(-2);
    for (i = 0; i < 3; i++) printf("%d ", counter());
    printf("%d %d\n", (int){5}, ((struct pt){1, 2}).y);
    return 0;
}
