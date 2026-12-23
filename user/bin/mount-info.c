/* mount-info: which parts of the tree are on which file system, told apart by
 * device number (the kernel has no call that lists mounts). */
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include "fsutil.h"
#include "util.h"

int main(void)
{
    struct stat root, st;
    struct vec names = { NULL, 0, 0 };
    int i;

    progname = "mount-info";
    if (stat("/", &root) || list_names("/", &names)) {
        warn_errno("/");
        return 1;
    }
    printf("%-12s device %lu\n", "/", (unsigned long)root.st_dev);
    for (i = 0; i < names.n; i++) {
        char *p = path_join("/", names.v[i]);
        if (!stat(p, &st) && st.st_dev != root.st_dev)
            printf("%-12s device %lu\n", p, (unsigned long)st.st_dev);
        free(p);
    }
    return finish_output(0);
}
