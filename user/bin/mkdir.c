/* mkdir [-p] [-m mode] dir... */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "util.h"

static int make(const char *path, unsigned mode, int parents)
{
    struct stat st;
    char *p, *s;

    if (parents) {
        p = xstrdup(path);
        for (s = p + 1; *s; s++)
            if (*s == '/' && s[-1] != '/') {
                *s = 0;
                if (mkdir(p, 0777) && errno != EEXIST && (stat(p, &st) || !S_ISDIR(st.st_mode))) {
                    warn_errno(p);
                    free(p);
                    return 1;
                }
                *s = '/';
            }
        free(p);
    }
    if (mkdir(path, mode)) {
        if (parents && errno == EEXIST && !stat(path, &st) && S_ISDIR(st.st_mode))
            return 0;
        warn_errno(path);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    int i = 1, parents = 0, status = 0;
    unsigned mode = 0777;

    progname = "mkdir";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        if (!strcmp(argv[i], "-p"))
            parents = 1;
        else if (!strcmp(argv[i], "-m") && i + 1 < argc)
            mode = (unsigned)strtoul(argv[++i], NULL, 8);
        else
            usage("[-p] [-m mode] dir...");
    }
    if (i == argc)
        usage("[-p] [-m mode] dir...");
    for (; i < argc; i++)
        status |= make(argv[i], mode, parents);
    return status;
}
