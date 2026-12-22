/* Variable arguments: every slot kind, alignment, forwarding, copies. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

struct s1 { char c; }; struct s3 { char c[3]; }; struct s8 { int a, b; }; struct d8 { double d; };
struct s5 { char c[5]; }; struct s12 { int a, b, c; };

static void walk(const char *f, ...)
{
    va_list ap, cp;
    int pass;
    va_start(ap, f);
    va_copy(cp, ap);
    for (pass = 0; pass < 2; pass++) {
        const char *p;
        for (p = f; *p; p++)
            switch (*p) {
            case 'i': printf(" %d", va_arg(ap, int)); break;
            case 'l': printf(" %lld", va_arg(ap, long long)); break;
            case 'd': printf(" %g", va_arg(ap, double)); break;
            case 's': printf(" %s", va_arg(ap, char *)); break;
            case '1': printf(" %c", va_arg(ap, struct s1).c); break;
            case '3': printf(" %.3s", va_arg(ap, struct s3).c); break;
            case '5': printf(" %.5s", va_arg(ap, struct s5).c); break;
            case '8': { struct s8 s = va_arg(ap, struct s8); printf(" {%d,%d}", s.a, s.b); break; }
            case 'D': printf(" %g", va_arg(ap, struct d8).d); break;
            case 'T': { struct s12 s = va_arg(ap, struct s12); printf(" {%d,%d,%d}", s.a, s.b, s.c); break; }
            }
        puts("");
        va_end(ap);
        if (!pass) va_copy(ap, cp);
    }
    va_end(cp);
}

static int sum8(int a, int b, int c, int d, int e, int f, int g, int h, int i, ...)
{
    va_list ap; int s = a + b + c + d + e + f + g + h + i, n;
    va_start(ap, i);
    while ((n = va_arg(ap, int)) != 0) s += n;
    va_end(ap);
    return s;
}
static double last(double x, int n, ...)
{
    va_list ap; va_start(ap, n);
    while (n--) x = va_arg(ap, double);
    va_end(ap);
    return x;
}
static int fmt(char *b, const char *f, ...)
{
    va_list ap; int n; va_start(ap, f); n = vsprintf(b, f, ap); va_end(ap); return n;
}

int main(void)
{
    struct s1 a = {'A'}; struct s3 b = {"xyz"}; struct s8 c = {1, 2}; struct d8 d = {2.5}; struct s5 e = {"12345"};
    struct s12 t = {7, 8, 9};
    char buf[100]; float f = 1.25f; short sh = -3; unsigned char uc = 250;
    walk("iiii", 1, 2, 3, 4);
    walk("ilil", 1, 2ll, 3, 4ll);
    walk("lidid", -1ll, 2, 3.5, 4, 5.5);
    walk("iiiiiiiiii", 1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
    walk("iiiiiildi", 1, 2, 3, 4, 5, 6, 7ll, 8.5, 9);
    walk("iiiiiiild", 1, 2, 3, 4, 5, 6, 7, 8ll, 9.5);
    walk("1358DTi", a, b, e, c, d, t, 99);
    walk("iiiiii8i8", 1, 2, 3, 4, 5, 6, c, 7, c);
    walk("iiiiiD8Tls", 1, 2, 3, 4, 5, d, c, t, 1ll, "end");
    walk("diii", f, sh, uc, 'x');
    printf("%d %g\n", sum8(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 0), last(0, 3, 1.0, 2.0, 3.0));
    printf("%d %s\n", fmt(buf, "%d-%s-%lld-%c", 42, "mid", 1ll << 40, 'z'), buf);
    return 0;
}
