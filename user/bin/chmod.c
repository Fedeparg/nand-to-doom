/* chmod [-R] mode file... */
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "fsutil.h"
#include "mode.h"
#include "util.h"

static const char *spec;
static int recursive;

static int change(const char *path)
{
    struct stat st;
    unsigned mode;
    int status = 0;

    if (stat(path, &st)) {
        warn_errno(path);
        return 1;
    }
    mode = (unsigned)st.st_mode;
    /* there is no umask here: a clause that names nobody takes 022 */
    mode_apply(spec, &mode, S_ISDIR(st.st_mode), 022);
    if (chmod(path, (mode_t)(mode & 07777))) {
        warn_errno(path);
        return 1;
    }
    if (recursive && S_ISDIR(st.st_mode)) {
        struct vec names = { NULL, 0, 0 };
        int i;
        if (list_names(path, &names)) {
            warn_errno(path);
            return 1;
        }
        for (i = 0; i < names.n; i++) {
            char *p = path_join(path, names.v[i]);
            status |= change(p);
            free(p);
        }
        vec_free(&names);
    }
    return status;
}

int main(int argc, char **argv)
{
    int i = 1, status = 0;
    unsigned probe = 0;

    progname = "chmod";
    if (i < argc && !strcmp(argv[i], "-R")) {
        recursive = 1;
        i++;
    }
    if (i < argc && !strcmp(argv[i], "--"))
        i++;
    if (argc - i < 2)
        usage("[-R] mode file...");
    spec = argv[i++];
    if (mode_apply(spec, &probe, 0, 022))
        die(1, "%s: invalid mode", spec);
    for (; i < argc; i++)
        status |= change(argv[i]);
    return status;
}
