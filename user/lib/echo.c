#include <stdio.h>
#include <string.h>

#include "escape.h"

int parse_escape(const char **pp, int zero_form)
{
    const char *p = *pp;
    int c = (unsigned char)*p, v = 0, n = 0;

    if (!c)
        return -2;
    p++;
    switch (c) {
    case 'a': c = '\a'; break;
    case 'b': c = '\b'; break;
    case 'c': c = -1; break;
    case 'e': c = 27; break;
    case 'f': c = '\f'; break;
    case 'n': c = '\n'; break;
    case 'r': c = '\r'; break;
    case 't': c = '\t'; break;
    case 'v': c = '\v'; break;
    case '\\': break;
    default:
        if (c >= '0' && c <= '7' && (!zero_form || c == '0')) {
            if (!zero_form)
                p--;
            while (n < 3 && *p >= '0' && *p <= '7') {
                v = v * 8 + *p++ - '0';
                n++;
            }
            c = v & 255;
            break;
        }
        return -2;
    }
    *pp = p;
    return c;
}

/* echo: -n, -e and -E; escapes are off unless -e. */
int do_echo(int argc, char **argv)
{
    int i = 1, newline = 1, escapes = 0;

    for (; i < argc && argv[i][0] == '-' && argv[i][1] &&
           strspn(argv[i] + 1, "neE") == strlen(argv[i] + 1); i++) {
        const char *o;
        for (o = argv[i] + 1; *o; o++) {
            if (*o == 'n')
                newline = 0;
            else
                escapes = *o == 'e';
        }
    }
    for (; i < argc; i++) {
        const char *s = argv[i];
        while (*s) {
            if (escapes && *s == '\\') {
                const char *q = s + 1;
                int c = parse_escape(&q, 1);
                if (c == -1)
                    return 0;
                if (c != -2) {
                    putchar(c);
                    s = q;
                    continue;
                }
            }
            putchar((unsigned char)*s++);
        }
        if (i + 1 < argc)
            putchar(' ');
    }
    if (newline)
        putchar('\n');
    return 0;
}
