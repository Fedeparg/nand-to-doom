/* POSIX getopt: options end at the first operand or at "--". */
#include <unistd.h>
#include <string.h>
#include <stdio.h>

char *optarg;
int optind = 1, opterr = 1, optopt;

int getopt(int argc, char *const argv[], const char *spec)
{
    static const char *next;
    const char *entry;
    int c, quiet = spec[0] == ':';

    if (optind == 0) {          /* reset */
        optind = 1;
        next = NULL;
    }
    optarg = NULL;
    if (!next || !*next) {
        const char *a;
        if (optind >= argc)
            return -1;
        a = argv[optind];
        if (a[0] != '-' || !a[1])
            return -1;
        if (a[1] == '-' && !a[2]) {
            optind++;
            return -1;
        }
        next = a + 1;
    }
    c = (unsigned char)*next++;
    entry = c == ':' ? NULL : strchr(spec, c);
    if (!*next)
        optind++;
    if (!entry) {
        optopt = c;
        if (opterr && !quiet)
            fprintf(stderr, "%s: unknown option -%c\n", argv[0], c);
        return '?';
    }
    if (entry[1] == ':') {
        if (*next) {
            optarg = (char *)next;
            optind++;
        } else if (optind < argc) {
            optarg = argv[optind++];
        } else {
            next = NULL;
            optopt = c;
            if (opterr && !quiet)
                fprintf(stderr, "%s: option -%c needs an argument\n", argv[0], c);
            return quiet ? ':' : '?';
        }
        next = NULL;
    }
    return c;
}
