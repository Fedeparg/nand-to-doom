/* rmdir [-p] dir... */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "util.h"

int main(int argc, char **argv)
{
    int i = 1, parents = 0, status = 0;

    progname = "rmdir";
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "-p"))
            parents = 1;
        else
            usage("[-p] dir...");
    }
    if (i == argc)
        usage("[-p] dir...");
    for (; i < argc; i++) {
        char *p = xstrdup(argv[i]), *s;
        for (;;) {
            if (rmdir(p)) {
                warn_errno(p);
                status = 1;
                break;
            }
            s = strrchr(p, '/');
            while (s && s > p && s[-1] == '/')
                s--;
            if (!parents || !s || s == p)
                break;
            *s = 0;
        }
        free(p);
    }
    return status;
}
