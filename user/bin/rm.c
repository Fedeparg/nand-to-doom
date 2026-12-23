/* rm [-dfRr] file... */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "fsutil.h"
#include "util.h"

/* "." and "..", with or without slashes after them, and the root by any name. */
static int untouchable(const char *path)
{
    struct stat st, root;
    char *last = path_last(path);
    int r = !strcmp(last, ".") || !strcmp(last, "..");

    free(last);
    return r || (!stat(path, &st) && !stat("/", &root) && st.st_dev == root.st_dev && st.st_ino == root.st_ino);
}

int main(int argc, char **argv)
{
    int i = 1, force = 0, recursive = 0, dirs = 0, status = 0;

    progname = "rm";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o;
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (o = argv[i] + 1; *o; o++) {
            if (*o == 'f')
                force = 1;
            else if (*o == 'r' || *o == 'R')
                recursive = 1;
            else if (*o == 'd')
                dirs = 1;
            else
                usage("[-dfRr] file...");
        }
    }
    if (i == argc && !force)
        usage("[-dfRr] file...");
    for (; i < argc; i++) {
        struct stat st;
        if (untouchable(argv[i])) {
            warn("%s: refusing to remove", argv[i]);
            status = 1;
            continue;
        }
        if (stat(argv[i], &st)) {
            if (!force || errno != ENOENT) {
                warn_errno(argv[i]);
                status = 1;
            }
            continue;
        }
        if (recursive) {
            status |= remove_tree(argv[i], force);
        } else if (S_ISDIR(st.st_mode)) {
            if (!dirs) {
                warn("%s: is a directory", argv[i]);
                status = 1;
            } else if (rmdir(argv[i])) {
                warn_errno(argv[i]);
                status = 1;
            }
        } else if (unlink(argv[i])) {
            warn_errno(argv[i]);
            status = 1;
        }
    }
    return status;
}
