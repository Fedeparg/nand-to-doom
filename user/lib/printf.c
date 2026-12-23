#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "escape.h"
#include "util.h"

static int status;

static const char *next_arg(int argc, char **argv, int *i)
{
    return *i < argc ? argv[(*i)++] : NULL;
}

static long long number(const char *s)
{
    char *end;
    long long v;

    if (!s || !*s)
        return 0;
    if (*s == '\'' || *s == '"')
        return (unsigned char)s[1];
    errno = 0;
    v = strtoll(s, &end, 0);
    if (*end || end == s || errno) {
        warn("printf: %s: invalid number", s);
        status = 1;
    }
    return v;
}

/* Prints the format once; returns 0 to stop all output (\c). */
static int once(const char *f, int argc, char **argv, int *i)
{
    while (*f) {
        char spec[64];
        size_t n = 0;
        int c, width = 0, prec = 0, have_w = 0, have_p = 0;

        if (*f == '\\') {
            const char *q = f + 1;
            c = parse_escape(&q, 0);
            if (c == -1)
                return 0;
            if (c == -2) {
                putchar('\\');
                f++;
            } else {
                putchar(c);
                f = q;
            }
            continue;
        }
        if (*f != '%') {
            putchar((unsigned char)*f++);
            continue;
        }
        if (f[1] == '%') {
            putchar('%');
            f += 2;
            continue;
        }
        spec[n++] = *f++;
        while (*f && strchr("-+ #0", *f) && n < 8)
            spec[n++] = *f++;
        if (*f == '*') {
            width = (int)number(next_arg(argc, argv, i));
            have_w = 1;
            f++;
        } else if (*f >= '0' && *f <= '9') {
            have_w = 1;
            while (*f >= '0' && *f <= '9')
                width = width * 10 + *f++ - '0';
        }
        if (*f == '.') {
            f++;
            have_p = 1;
            if (*f == '*') {
                prec = (int)number(next_arg(argc, argv, i));
                f++;
            } else {
                while (*f >= '0' && *f <= '9')
                    prec = prec * 10 + *f++ - '0';
            }
        }
        c = (unsigned char)*f;
        if (!c || !strchr("diouxXcsbfFeEgG", c)) {
            warn("printf: invalid format");
            status = 1;
            return 0;
        }
        f++;
        if (have_w)
            spec[n++] = '*';
        if (have_p) {
            spec[n++] = '.';
            spec[n++] = '*';
        }
#define EMIT(v) do { \
        if (have_w && have_p) printf(spec, width, prec, v); \
        else if (have_w) printf(spec, width, v); \
        else if (have_p) printf(spec, prec, v); \
        else printf(spec, v); } while (0)
        if (c == 'b') {
            const char *s = next_arg(argc, argv, i);
            struct buf b = { NULL, 0, 0 };
            int stop = 0;
            if (!s)
                s = "";
            while (*s && !stop) {
                if (*s == '\\') {
                    const char *q = s + 1;
                    int e = parse_escape(&q, 1);
                    if (e == -1) {
                        stop = 1;
                        continue;
                    }
                    if (e != -2) {
                        buf_addc(&b, e);
                        s = q;
                        continue;
                    }
                }
                buf_addc(&b, *s++);
            }
            if (!have_w && !have_p) {
                fwrite(buf_str(&b), 1, b.n, stdout);
            } else {
                spec[n++] = 's';
                spec[n] = 0;
                EMIT(buf_str(&b));
            }
            buf_free(&b);
            if (stop)
                return 0;
        } else if (c == 's') {
            const char *s = next_arg(argc, argv, i);
            spec[n++] = 's';
            spec[n] = 0;
            EMIT(s ? s : "");
        } else if (c == 'c') {
            const char *s = next_arg(argc, argv, i);
            if (s && *s) {
                spec[n++] = 'c';
                spec[n] = 0;
                if (have_w)
                    printf(spec, width, *s);
                else
                    printf(spec, *s);
            }
        } else if (strchr("diouxX", c)) {
            long long v = number(next_arg(argc, argv, i));
            spec[n++] = 'l';
            spec[n++] = 'l';
            spec[n++] = (char)c;
            spec[n] = 0;
            if (c == 'd' || c == 'i')
                EMIT(v);
            else
                EMIT((unsigned long long)v);
        } else {
            const char *s = next_arg(argc, argv, i);
            double v = s ? strtod(s, NULL) : 0;
            spec[n++] = (char)c;
            spec[n] = 0;
            EMIT(v);
        }
#undef EMIT
    }
    return 1;
}

int do_printf(int argc, char **argv)
{
    int i = 1;
    const char *format;

    status = 0;
    if (i < argc && !strcmp(argv[i], "--"))
        i++;
    if (i >= argc) {
        warn("printf: usage: printf format [argument...]");
        return 2;
    }
    format = argv[i++];
    for (;;) {
        int start = i;
        if (!once(format, argc, argv, &i) || i >= argc || i == start)
            break;
    }
    return status;
}
