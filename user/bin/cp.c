/* cp [-fipRr] source... target */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "fsutil.h"
#include "util.h"

int main(int argc, char **argv)
{
    int i = 1, flags = 0, status = 0;
    struct stat st;
    const char *target;
    int into;

    progname = "cp";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o;
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (o = argv[i] + 1; *o; o++) {
            if (*o == 'r' || *o == 'R' || *o == 'a')
                flags |= COPY_RECURSIVE;
            else if (*o != 'f' && *o != 'p')    /* there is nothing else to preserve */
                usage("[-fpRr] source... target");
        }
    }
    if (argc - i < 2)
        usage("[-fpRr] source... target");
    target = argv[argc - 1];
    into = !stat(target, &st) && S_ISDIR(st.st_mode);
    if (argc - i > 2 && !into)
        die(1, "%s: not a directory", target);
    for (; i < argc - 1; i++) {
        char *dest = into ? path_join(target, path_base(argv[i])) : xstrdup(target);
        status |= copy_tree(argv[i], dest, flags);
        free(dest);
    }
    return status;
}
