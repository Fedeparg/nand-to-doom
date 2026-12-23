/* seq [-w] [-s sep] [first [step]] last   (integers) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

int main(int argc, char **argv)
{
    int i = 1, pad = 0, width = 0, any = 0;
    const char *sep = "\n";
    long long v[3], first = 1, step = 1, last, x;

    progname = "seq";
    for (; i < argc && argv[i][0] == '-' && argv[i][1] && strchr("ws", argv[i][1]); i++) {
        if (argv[i][1] == 'w')
            pad = 1;
        else
            sep = argv[i][2] ? argv[i] + 2 : (i + 1 < argc ? argv[++i] : "");
    }
    if (argc - i < 1 || argc - i > 3)
        usage("[-w] [-s sep] [first [step]] last");
    {
        int n = argc - i, k;
        for (k = 0; k < n; k++) {
            char *end;
            v[k] = strtoll(argv[i + k], &end, 10);
            if (*end || end == argv[i + k])
                die(1, "%s: not an integer", argv[i + k]);
            if (pad && (int)strlen(argv[i + k]) > width && (n < 3 || k != 1))
                width = (int)strlen(argv[i + k]);
        }
        last = v[n - 1];
        if (n > 1)
            first = v[0];
        if (n > 2)
            step = v[1];
    }
    if (!step)
        die(1, "zero step");
    for (x = first; step > 0 ? x <= last : x >= last; x += step) {
        printf("%s%0*lld", any ? sep : "", width, x);
        any = 1;
        if (ferror(stdout))
            break;
    }
    if (any)
        putchar('\n');
    return finish_output(0);
}
