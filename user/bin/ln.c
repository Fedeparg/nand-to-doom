/* ln [-f] target [name] | ln [-f] target... directory
 * Hard links only: the file system interface has no symbolic links. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "fsutil.h"
#include "util.h"

int main(int argc, char **argv)
{
    int i = 1, force = 0, status = 0, into = 0;
    const char *last;
    struct stat st;

    progname = "ln";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        if (!strcmp(argv[i], "-f"))
            force = 1;
        else if (!strcmp(argv[i], "-s"))
            die(1, "symbolic links are not supported");
        else
            usage("[-f] target [name] | target... directory");
    }
    if (i == argc)
        usage("[-f] target [name] | target... directory");
    last = argc - i > 1 ? argv[argc - 1] : ".";
    into = !stat(last, &st) && S_ISDIR(st.st_mode);
    if (argc - i > 2 && !into)
        die(1, "%s: not a directory", last);
    if (argc - i > 1)
        argc--;
    for (; i < argc; i++) {
        char *name = into ? path_into(last, argv[i]) : xstrdup(last);
        struct stat from, to;

        if (force && !stat(name, &to)) {
            if (!stat(argv[i], &from) && from.st_dev == to.st_dev && from.st_ino == to.st_ino) {
                warn("%s and %s are the same file", argv[i], name);
                status = 1;
                free(name);
                continue;
            }
            /* keep the old name if the new link cannot be made */
            if (!stat(argv[i], &from) && !S_ISDIR(from.st_mode))
                unlink(name);
        }
        if (link(argv[i], name)) {
            warn_errno(name);
            status = 1;
        }
        free(name);
    }
    return status;
}
