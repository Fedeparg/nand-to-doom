/* od [-A d|o|x|n] [-t o1|o2|x1|x2|d1|d2|u1|u2|c] [-bcdox] [-v] [file...] */
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "util.h"

static int size = 2, kind = 'o', radix = 'o', verbose;

static void address(unsigned long a)
{
    if (radix == 'o')
        printf("%07lo", a);
    else if (radix == 'd')
        printf("%07lu", a);
    else if (radix == 'x')
        printf("%06lx", a);
}

static void line(const unsigned char *p, int n)
{
    int i;
    for (i = 0; i < n; i += size) {
        unsigned v = p[i];
        if (size == 2)
            v |= (unsigned)(i + 1 < n ? p[i + 1] : 0) << 8;
        if (kind == 'c') {
            const char *e = v == 0 ? "\\0" : v == 7 ? "\\a" : v == 8 ? "\\b" : v == 12 ? "\\f"
                            : v == 10 ? "\\n" : v == 13 ? "\\r" : v == 9 ? "\\t" : v == 11 ? "\\v" : NULL;
            if (e)
                printf("  %s", e);
            else if (v >= 32 && v < 127)
                printf("   %c", (int)v);
            else
                printf(" %03o", v);
        } else if (kind == 'o') {
            printf(" %0*o", size == 1 ? 3 : 6, v);
        } else if (kind == 'x') {
            printf(" %0*x", 2 * size, v);
        } else if (kind == 'u') {
            printf(" %*u", size == 1 ? 3 : 5, v);
        } else {
            int s = size == 1 ? (v > 127 ? (int)v - 256 : (int)v)
                              : (v > 32767 ? (int)v - 65536 : (int)v);
            printf(" %*d", size == 1 ? 4 : 6, s);
        }
    }
    putchar('\n');
}

static void set_type(const char *t)
{
    kind = *t;
    size = kind == 'c' ? 1 : t[1] == '1' ? 1 : 2;
    if (!strchr("oxducz", kind))
        usage("unsupported type");
}

int main(int argc, char **argv)
{
    int i = 1, n = 0, status = 0, c, star = 0, have_prev = 0;
    unsigned char buf[16], prev[16];
    unsigned long at = 0;

    progname = "od";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o = argv[i] + 1;
        if (*o == 'A' || *o == 't') {
            const char *a = o[1] ? o + 1 : (i + 1 < argc ? argv[++i] : "");
            if (*o == 'A')
                radix = *a;
            else
                set_type(a);
            continue;
        }
        for (; *o; o++) {
            switch (*o) {
            case 'b': set_type("o1"); break;
            case 'c': set_type("c"); break;
            case 'd': set_type("u2"); break;
            case 'o': set_type("o2"); break;
            case 'x': set_type("x2"); break;
            case 'v': verbose = 1; break;
            default: usage("[-A radix] [-t type] [-bcdoxv] [file...]");
            }
        }
    }
    do {
        FILE *f = open_input(i < argc ? argv[i] : "-");
        if (!f) {
            status = 1;
            continue;
        }
        while ((c = getc(f)) != EOF) {
            buf[n++] = (unsigned char)c;
            if (n < 16)
                continue;
            if (!verbose && have_prev && !memcmp(buf, prev, 16)) {
                if (!star)
                    puts("*");
                star = 1;
            } else {
                address(at);
                line(buf, n);
                star = 0;
            }
            memcpy(prev, buf, 16);
            have_prev = 1;
            at += 16;
            n = 0;
        }
        close_input(f);
    } while (++i < argc);
    if (n) {
        address(at);
        line(buf, n);
        at += (unsigned long)n;
    }
    if (radix != 'n') {
        address(at);
        putchar('\n');
    }
    return finish_output(status);
}
