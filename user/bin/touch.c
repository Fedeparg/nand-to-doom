/* touch [-c] file...
 * There is no utime call in the kernel: an existing file is "written" by
 * truncating it to its own size, which updates the modification time. */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "util.h"

int main(int argc, char **argv)
{
    int i = 1, create = 1, status = 0;

    progname = "touch";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "-c"))
            create = 0;
        else if (!strcmp(argv[i], "--")) {
            i++;
            break;
        } else
            usage("[-c] file...");
    }
    if (i == argc)
        usage("[-c] file...");
    for (; i < argc; i++) {
        struct stat st;
        int fd;
        if (stat(argv[i], &st)) {
            if (!create)
                continue;
            fd = open(argv[i], O_WRONLY | O_CREAT, 0666);
        } else if (S_ISREG(st.st_mode)) {
            fd = open(argv[i], O_WRONLY);
            if (fd >= 0 && ftruncate(fd, (off_t)st.st_size)) {
                warn_errno(argv[i]);
                status = 1;
            }
        } else {
            continue;
        }
        if (fd < 0) {
            warn_errno(argv[i]);
            status = 1;
        } else {
            close(fd);
        }
    }
    return status;
}
