/* Scopes, pointers, function pointers, enums, sizeof, strings, qualifiers. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int (*binop)(int, int);
typedef struct list { int v; struct list *next; } list;
static int add(int a, int b) { return a + b; }
static int sub(int a, int b) { return a - b; }
static binop pick(char c) { return c == '+' ? add : &sub; }
static int apply(int f(int, int), int a, int b) { return (*f)(a, b) + (**f)(1, 1) + f(0, 0); }
static int old(a, b, c) char a; float b; short *c; { return a + (int)b + *c; }
int fwd(int);
extern int ext; int ext = 4;
static inline int sq(int x) { return x * x; }
inline int plain_inline(int x) { return x + 1; }
extern int plain_inline(int);
enum color { RED, GREEN = 3, BLUE };
static int matrix[3][5];
static int sum(int m[][5], int n) { int i, j, s = 0; for (i = 0; i < n; i++) for (j = 0; j < 5; j++) s += m[i][j]; return s; }
_Static_assert(sizeof(int) == 4, "int");
static const volatile int cv = 3;

static list *push(list *l, int v) { list *n = malloc(sizeof *n); n->v = v; n->next = l; return n; }
static int depth(int n) { char pad[100]; pad[n % 100] = 1; return n ? depth(n - 1) + pad[n % 100] : 0; }
int fwd(int x) { return x ? fwd(x - 1) + 2 : 1; }
static void swap(int *a, int *b) { int t = *a; *a = *b; *b = t; }

int main(void)
{
    int i, *p = &i, **pp = &p, arr[10], *q;
    char s[] = "string" " " "joined\t\x41\101", *cp = s;
    binop table[2] = {add, sub};
    list *l = NULL;
    enum color col = BLUE;
    int (*pm)[5] = matrix;
    const char *fn = __func__;
    short sh = 7;
    unsigned char bytes[4] = {1, 2, 3, 4};

    **pp = 5; printf("%d %d %d\n", i, *p, p == &i);
    printf("%d %d %d %d\n", pick('+')(3, 4), pick('-')(3, 4), apply(add, 5, 6), table[1](9, 1));
    printf("%d %d %d %d\n", old('a', 2.9, &sh), fwd(10), sq(ext), plain_inline(1));
    for (i = 0; i < 10; i++) arr[i] = i * i;
    q = arr + 7; printf("%d %d %d %d %d\n", *q, q[-2], (int)(q - arr), *--q, 2[arr]);
    printf("%d %d %d\n", q > arr, arr + 10 == &arr[10], !q);
    for (i = 0; i < 15; i++) matrix[i / 5][i % 5] = i;
    printf("%d %d %d %d\n", sum(matrix, 3), pm[1][2], (*(pm + 2))[4], (int)sizeof *pm);
    printf("%s %u %u %u\n", s, (unsigned)sizeof s, (unsigned)strlen(s), (unsigned)sizeof "ab\0c");
    while (*cp) cp++; printf("%d %c\n", (int)(cp - s), cp[-1]);
    for (i = 0; i < 5; i++) l = push(l, i); for (i = 0; l; l = l->next) i = i * 10 + l->v; printf("%d\n", i);
    printf("%d %d %d %s\n", RED, GREEN, col, fn);
    printf("%d %d\n", depth(1000), cv);
    printf("%u %u %u %u\n", (unsigned)sizeof(char[7]), (unsigned)sizeof arr, (unsigned)sizeof(int *), (unsigned)sizeof(i++));
    i = 3; i += i++ * 0 + 1; printf("%d\n", i > 0);
    swap(&arr[1], &arr[9]); printf("%d %d\n", arr[1], arr[9]);
    { extern int ext; ext++; printf("%d\n", ext); }
    { typedef char T; { T T = 'k'; printf("%c\n", T); } }
    { struct tag { int a; } x = {1}; { struct tag { char b[9]; } y; printf("%d %d %d\n", x.a, (int)sizeof x, (int)sizeof y); } }
    printf("%x\n", *(unsigned *)(void *)bytes);
    printf("%s\n", &"offset"[3]); printf("%c\n", "abc"[1]);
    (void)0; ;
    { unsigned u = 10; int cnt = 0; while (u-- > 0) cnt++; printf("%d %u\n", cnt, u); }
    { char *a = "x", *b = 0; printf("%d %d %d\n", a && 1, b || 0, !b); }
    { int v = 1, w; w = v = 7; printf("%d %d\n", v, w); v = w == 7 ? v ? 10 : 20 : 30; printf("%d\n", v); }
    exit(0);
}
