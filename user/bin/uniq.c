/* uniq [-cdiu] [-f fields] [-s chars] [input [output]] */
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "util.h"

static long skip_f, skip_c;
static int icase;

static const char *key(const char *s)
{
    long i;
    for (i = 0; i < skip_f; i++) {
        while (*s == ' ' || *s == '\t')
            s++;
        while (*s && *s != ' ' && *s != '\t')
            s++;
    }
    for (i = 0; i < skip_c && *s; i++)
        s++;
    return s;
}

static int same(const char *a, const char *b)
{
    a = key(a);
    b = key(b);
    if (!icase)
        return !strcmp(a, b);
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b))
        a++, b++;
    return !*a && !*b;
}

int main(int argc, char **argv)
{
    int i = 1, count = 0, dups = 0, singles = 0, have;
    struct buf prev = { NULL, 0, 0 }, cur = { NULL, 0, 0 };
    FILE *in, *out = stdout;
    unsigned long n = 0;

    progname = "uniq";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o = argv[i] + 1;
        if (*o == 'f' || *o == 's') {
            const char *a = o[1] ? o + 1 : (i + 1 < argc ? argv[++i] : "");
            if (!parse_count(a, *o == 'f' ? &skip_f : &skip_c))
                usage("[-cdiu] [-f n] [-s n] [input [output]]");
            continue;
        }
        for (; *o; o++) {
            if (*o == 'c')
                count = 1;
            else if (*o == 'd')
                dups = 1;
            else if (*o == 'u')
                singles = 1;
            else if (*o == 'i')
                icase = 1;
            else
                usage("[-cdiu] [-f n] [-s n] [input [output]]");
        }
    }
    in = open_input(i < argc ? argv[i] : "-");
    if (!in)
        return 1;
    if (i + 1 < argc && !(out = fopen(argv[i + 1], "w"))) {
        warn_errno(argv[i + 1]);
        return 1;
    }
    have = read_line(in, &prev, NULL);
    while (have) {
        int more = read_line(in, &cur, NULL);
        n++;
        if (more && same(prev.p, cur.p))
            continue;
        if ((!dups || n > 1) && (!singles || n == 1)) {
            if (count)
                fprintf(out, "%7lu ", n);
            fprintf(out, "%s\n", prev.p);
        }
        n = 0;
        have = more;
        if (more) {
            struct buf t = prev;
            prev = cur;
            cur = t;
        }
    }
    if (out != stdout && fclose(out))
        return 1;
    return finish_output(0);
}
