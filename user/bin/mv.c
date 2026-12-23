/* mv [-f] source... target */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "fsutil.h"
#include "util.h"

int main(int argc, char **argv)
{
    int i = 1, status = 0, into;
    struct stat st;
    const char *target;

    progname = "mv";
    while (i < argc && (!strcmp(argv[i], "-f") || !strcmp(argv[i], "--")))
        i++;
    if (argc - i < 2)
        usage("[-f] source... target");
    target = argv[argc - 1];
    into = !stat(target, &st) && S_ISDIR(st.st_mode);
    if (argc - i > 2 && !into)
        die(1, "%s: not a directory", target);
    for (; i < argc - 1; i++) {
        char *dest = into ? path_join(target, path_base(argv[i])) : xstrdup(target);
        if (rename(argv[i], dest)) {
            if (errno != EXDEV) {
                warn_errno(argv[i]);
                status = 1;
            } else if (copy_tree(argv[i], dest, COPY_RECURSIVE | COPY_PRESERVE) || remove_tree(argv[i], 0)) {
                status = 1;
            }
        }
        free(dest);
    }
    return status;
}
