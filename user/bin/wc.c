/* wc [-clmw] [file...] */
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "util.h"

static int sl, sw, sc, width;

static void report(unsigned long l, unsigned long w, unsigned long c, const char *name)
{
    int first = 1;
    if (sl) {
        printf("%*lu", width, l);
        first = 0;
    }
    if (sw) {
        printf("%s%*lu", first ? "" : " ", width, w);
        first = 0;
    }
    if (sc)
        printf("%s%*lu", first ? "" : " ", width, c);
    if (name)
        printf(" %s", name);
    putchar('\n');
}

int main(int argc, char **argv)
{
    int i = 1, status = 0, n, k;
    unsigned long tl = 0, tw = 0, tc = 0, total = 0;

    progname = "wc";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o;
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (o = argv[i] + 1; *o; o++) {
            if (*o == 'l')
                sl = 1;
            else if (*o == 'w')
                sw = 1;
            else if (*o == 'c' || *o == 'm')
                sc = 1;
            else
                usage("[-clmw] [file...]");
        }
    }
    if (!sl && !sw && !sc)
        sl = sw = sc = 1;
    n = argc - i;
    /* columns are sized from the total size of the regular files */
    for (k = i; k < argc; k++) {
        struct stat st;
        if (!stat(argv[k], &st) && S_ISREG(st.st_mode))
            total += (unsigned long)st.st_size;
    }
    width = 1;
    if (sl + sw + sc > 1 || n > 1) {
        for (; total >= 10; total /= 10)
            width++;
        if (!n)
            width = 7;
        for (k = i; k < argc; k++)
            if (!strcmp(argv[k], "-"))
                width = 7;
    }
    do {
        const char *name = i < argc ? argv[i] : NULL;
        FILE *f = open_input(name ? name : "-");
        unsigned long l = 0, w = 0, c = 0;
        int ch, inword = 0;

        if (!f) {
            status = 1;
            continue;
        }
        while ((ch = getc(f)) != EOF) {
            c++;
            if (ch == '\n')
                l++;
            if (isspace(ch)) {
                inword = 0;
            } else if (!inword) {
                inword = 1;
                w++;
            }
        }
        close_input(f);
        report(l, w, c, name);
        tl += l;
        tw += w;
        tc += c;
    } while (++i < argc);
    if (n > 1)
        report(tl, tw, tc, "total");
    return finish_output(status);
}
