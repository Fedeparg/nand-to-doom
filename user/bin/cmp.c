/* cmp [-ls] file1 file2 */
#include <stdio.h>
#include <string.h>

#include "util.h"

int main(int argc, char **argv)
{
    int i = 1, verbose = 0, silent = 0, a, b, differ = 0;
    FILE *f, *g;
    unsigned long at = 0, line = 1;

    progname = "cmp";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "-l"))
            verbose = 1;
        else if (!strcmp(argv[i], "-s"))
            silent = 1;
        else {
            warn("unknown option %s", argv[i]);
            return 2;
        }
    }
    if (argc - i != 2)
        usage("[-ls] file1 file2");
    f = strcmp(argv[i], "-") ? fopen(argv[i], "r") : stdin;
    if (!f) {
        if (!silent)
            warn_errno(argv[i]);
        return 2;
    }
    g = strcmp(argv[i + 1], "-") ? fopen(argv[i + 1], "r") : stdin;
    if (!g) {
        if (!silent)
            warn_errno(argv[i + 1]);
        return 2;
    }
    for (;;) {
        a = getc(f);
        b = getc(g);
        at++;
        if (a == b) {
            if (a == EOF)
                break;
            if (a == '\n')
                line++;
            continue;
        }
        if (a == EOF || b == EOF) {
            if (!silent) {
                fflush(stdout);
                fprintf(stderr, "cmp: EOF on %s\n", argv[a == EOF ? i : i + 1]);
            }
            return 1;
        }
        differ = 1;
        if (verbose) {
            printf("%lu %3o %3o\n", at, (unsigned)a, (unsigned)b);
            continue;
        }
        if (!silent)
            printf("%s %s differ: char %lu, line %lu\n", argv[i], argv[i + 1], at, line);
        break;
    }
    return finish_output(differ);
}
