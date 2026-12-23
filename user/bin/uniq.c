/* uniq [-cdiu] [-f fields] [-s chars] [input [output]] */
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "util.h"

static long skip_f, skip_c;
static int icase;

/* Lines may contain NUL: the length counts, not the terminator. */
static size_t key(const struct buf *l)
{
    size_t at = 0;
    long i;
    for (i = 0; i < skip_f && at < l->n; i++) {
        while (at < l->n && (l->p[at] == ' ' || l->p[at] == '\t'))
            at++;
        while (at < l->n && l->p[at] != ' ' && l->p[at] != '\t')
            at++;
    }
    return (size_t)skip_c < l->n - at ? at + (size_t)skip_c : l->n;
}

static int same(const struct buf *x, const struct buf *y)
{
    size_t i = key(x), j = key(y);

    if (x->n - i != y->n - j)
        return 0;
    if (!icase)
        return !memcmp(x->p + i, y->p + j, x->n - i);
    while (i < x->n && tolower((unsigned char)x->p[i]) == tolower((unsigned char)y->p[j]))
        i++, j++;
    return i == x->n;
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
        if (more && same(&prev, &cur))
            continue;
        if ((!dups || n > 1) && (!singles || n == 1)) {
            if (count)
                fprintf(out, "%7lu ", n);
            fwrite(prev.p, 1, prev.n, out);
            putc('\n', out);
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
