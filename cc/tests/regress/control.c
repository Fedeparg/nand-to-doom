/* Statements: loops, switch in all shapes, goto, short-circuit evaluation. */
#include <stdio.h>

static int trace(int v) { printf("<%d>", v); return v; }

static int dense(int x)
{
    switch (x) {
    case 1: return 10; case 2: return 20; case 3: return 30; case 4: x = 5; /* fall through */
    case 5: return 50 + x; case 7: return 70; case 8: return 80; default: return -1;
    }
}
static int sparse(int x)
{
    int r = 0;
    switch (x) {
    case -1000: r = 1; break; case -1: r = 2; break; case 0: r = 3; break; case 77: r = 4; break;
    case 1000: r = 5; break; case 0x7fffffff: r = 6; break; case -0x7fffffff - 1: r = 7; break;
    case 100000: r = 8; case 100001: r += 9;
    }
    return r;
}
static int wide(long long x)
{
    switch (x) { case 1: return 1; case 0x100000001ll: return 2; case -1: return 3; default: return 0; }
}
static int chars(char c) { switch (c) { case 'a': case 'e': return 1; case '\377': return 2; } return 0; }
static int nodefault(unsigned u) { switch (u) { case 4000000000u: return 1; } return 0; }

static void duff(char *to, const char *from, int count)
{
    int n = (count + 7) / 8;
    switch (count % 8) {
    case 0: do { *to++ = *from++;
    case 7: *to++ = *from++; case 6: *to++ = *from++; case 5: *to++ = *from++; case 4: *to++ = *from++;
    case 3: *to++ = *from++; case 2: *to++ = *from++; case 1: *to++ = *from++;
            } while (--n > 0);
    }
}

static int gotos(int n)
{
    int s = 0;
again:
    if (n == 0) goto done;
    s += n--;
    goto again;
done:
    { int k = 3; loop: s++; if (--k) goto loop; }
    return s;
}

int main(void)
{
    int i, j, n = 0;
    static const int xs[] = {-1000, -1, 0, 1, 77, 1000, 0x7fffffff, -0x7fffffff - 1, 100000, 100001, 5};
    char buf[32] = {0};

    for (i = -1; i < 10; i++) printf("%d ", dense(i));
    for (i = 0; i < 11; i++) printf("%d ", sparse(xs[i]));
    printf("%d %d %d %d\n", wide(1), wide(0x100000001ll), wide(-1), wide(0x200000001ll));
    printf("%d %d %d %d %d\n", chars('e'), chars((char)255), chars('z'), nodefault(4000000000u), nodefault(1));
    duff(buf, "The quick brown fox jumps", 25); puts(buf);
    printf("%d\n", gotos(10));
    for (i = 0, j = 10; i < j; i++, j--) { if (i == 2) continue; if (j == 6) break; n += i * j; }
    printf("%d %d %d\n", i, j, n);
    i = 0; while (1) { if (++i > 5) break; if (i & 1) continue; n += i; } printf("%d %d\n", i, n);
    do { i--; if (i == 3) continue; n++; } while (i > 0); printf("%d %d\n", i, n);
    for (;;) { for (;;) break; break; }
    if (trace(0) && trace(1)) puts("no"); else puts("else");
    if (trace(1) || trace(2)) puts("yes");
    i = trace(3) && trace(0) || trace(4) && !trace(0); printf("%d\n", i);
    i = (trace(1), trace(2)) ? trace(3) : trace(4); printf("%d\n", i);
    i = trace(0) ? 1 : trace(5) ? 2 : 3; printf("%d\n", i);
    for (int k = 0; k < 3; k++) { int k = 7; printf("%d ", k); } puts("");
    switch (3) { int x; case 3: x = 9; printf("%d\n", x); }
    switch (i) { default: puts("def"); case 99: puts("99"); break; case 1: puts("1"); }
    { int x = 5; { int x = 6; i = x; } printf("%d %d\n", i, x); }
    if (0) { lab: puts("inside"); } else if (n > 0) { n = -1; goto lab; }
    return 0;
}
