/* basename path [suffix] */
#include <stdio.h>
#include <string.h>

#include "util.h"

int main(int argc, char **argv)
{
    char *s;
    size_t n;

    progname = "basename";
    if (argc < 2 || argc > 3)
        usage("path [suffix]");
    s = argv[1];
    n = strlen(s);
    while (n > 1 && s[n - 1] == '/')
        s[--n] = 0;
    if (strcmp(s, "/") && strrchr(s, '/'))
        s = strrchr(s, '/') + 1;
    n = strlen(s);
    if (argc == 3) {
        size_t m = strlen(argv[2]);
        if (m < n && !strcmp(s + n - m, argv[2]))
            s[n - m] = 0;
    }
    puts(s);
    return finish_output(0);
}
