/* which name... */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "util.h"

static int show(const char *full)
{
    struct stat st;
    if (stat(full, &st) || !S_ISREG(st.st_mode) || !(st.st_mode & 0111))
        return 0;
    puts(full);
    return 1;
}

int main(int argc, char **argv)
{
    int i, status = 0, all = argc > 1 && !strcmp(argv[1], "-a");

    progname = "which";
    for (i = 1 + all; i < argc; i++) {
        const char *path = getenv("PATH");
        int found = 0;
        if (strchr(argv[i], '/')) {
            found = show(argv[i]);
        } else {
            if (!path)
                path = "/bin";
            while (path && (all || !found)) {
                const char *end = strchr(path, ':');
                char *dir = xstrndup(path, end ? (size_t)(end - path) : strlen(path));
                char *full = path_join(*dir ? dir : ".", argv[i]);
                found |= show(full);
                free(dir);
                free(full);
                path = end ? end + 1 : NULL;
            }
        }
        if (!found)
            status = 1;
    }
    return finish_output(status);
}
