/* head [-n lines | -c bytes | -lines] [file...] */
#include <stdio.h>
#include <string.h>

#include "util.h"

int main(int argc, char **argv)
{
    int i = 1, bytes = 0, status = 0, multi, first = 1;
    long count = 10;

    progname = "head";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *a = argv[i] + 1;
        if (!strcmp(a, "-")) {
            i++;
            break;
        }
        if (*a == 'n' || *a == 'c') {
            bytes = *a == 'c';
            a = a[1] ? a + 1 : (i + 1 < argc ? argv[++i] : "");
        }
        if (!parse_count(a, &count) || count < 0)
            usage("[-n lines | -c bytes] [file...]");
    }
    multi = argc - i > 1;
    do {
        const char *name = i < argc ? argv[i] : "-";
        FILE *f = open_input(name);
        long left = count;
        int c;

        if (!f) {
            status = 1;
            continue;
        }
        if (multi) {
            printf("%s==> %s <==\n", first ? "" : "\n",
                   strcmp(name, "-") ? name : "standard input");
            first = 0;
        }
        while (left > 0 && (c = getc(f)) != EOF) {
            putchar(c);
            if (bytes || c == '\n')
                left--;
        }
        close_input(f);
    } while (++i < argc);
    return finish_output(status);
}
