/* cut -b list | -c list | -f list [-d char] [-s] [file...] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

#define MAXRANGE 64

static struct { long lo, hi; } ranges[MAXRANGE];
static int nranges;

static int selected(long k)
{
    int i;
    for (i = 0; i < nranges; i++)
        if (k >= ranges[i].lo && k <= ranges[i].hi)
            return 1;
    return 0;
}

static void parse_list(const char *s)
{
    while (*s) {
        char *end;
        long lo = 1, hi;
        if (*s != '-') {
            lo = strtol(s, &end, 10);
            if (end == s || lo < 1)
                die(1, "invalid list");
            s = end;
        }
        hi = lo;
        if (*s == '-') {
            s++;
            hi = 0x7fffffffL;
            if (*s >= '0' && *s <= '9') {
                hi = strtol(s, &end, 10);
                s = end;
            }
        }
        if (hi < lo || nranges == MAXRANGE)
            die(1, "invalid list");
        ranges[nranges].lo = lo;
        ranges[nranges].hi = hi;
        nranges++;
        if (*s == ',' || *s == ' ')
            s++;
        else if (*s)
            die(1, "invalid list");
    }
}

int main(int argc, char **argv)
{
    int i = 1, mode = 0, delim = '\t', only = 0, status = 0;
    struct buf line = { NULL, 0, 0 };

    progname = "cut";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o = argv[i] + 1, *arg;
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        if (!strcmp(o, "s")) {
            only = 1;
            continue;
        }
        if (!strchr("bcfd", *o))
            usage("-b list | -c list | -f list [-d char] [-s] [file...]");
        arg = o[1] ? o + 1 : (i + 1 < argc ? argv[++i] : "");
        if (*o == 'd') {
            delim = (unsigned char)*arg;
        } else {
            mode = *o;
            parse_list(arg);
        }
    }
    if (!mode)
        usage("-b list | -c list | -f list [-d char] [-s] [file...]");
    do {
        FILE *f = open_input(i < argc ? argv[i] : "-");
        if (!f) {
            status = 1;
            continue;
        }
        while (read_line(f, &line, NULL)) {
            size_t k;
            if (mode != 'f') {
                for (k = 0; k < line.n; k++)
                    if (selected((long)k + 1))
                        putchar((unsigned char)line.p[k]);
                putchar('\n');
            } else if (!memchr(line.p, delim, line.n)) {
                if (!only) {
                    fwrite(line.p, 1, line.n, stdout);
                    putchar('\n');
                }
            } else {
                long field = 1;
                int wrote = 0;
                size_t start = 0;
                for (k = 0; k <= line.n; k++)
                    if (k == line.n || line.p[k] == delim) {
                        if (selected(field)) {
                            if (wrote)
                                putchar(delim);
                            fwrite(line.p + start, 1, k - start, stdout);
                            wrote = 1;
                        }
                        field++;
                        start = k + 1;
                    }
                putchar('\n');
            }
        }
        close_input(f);
    } while (++i < argc);
    return finish_output(status);
}
