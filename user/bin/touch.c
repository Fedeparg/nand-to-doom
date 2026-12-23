/* touch [-acm] [-r file | -d @seconds] file... */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "util.h"

int main(int argc, char **argv)
{
    int i = 1, create = 1, which = 0, status = 0;
    struct timespec ts[2];
    struct stat ref;
    long seconds;

    progname = "touch";
    ts[0].tv_sec = ts[1].tv_sec = 0;
    ts[0].tv_nsec = ts[1].tv_nsec = UTIME_NOW;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o;
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (o = argv[i] + 1; *o; o++) {
            if (*o == 'c') {
                create = 0;
            } else if (*o == 'a') {
                which |= 1;
            } else if (*o == 'm') {
                which |= 2;
            } else if (*o == 'r' && i + 1 < argc) {
                if (stat(argv[++i], &ref)) {
                    warn_errno(argv[i]);
                    return 1;
                }
                ts[0].tv_sec = ref.st_atime;
                ts[1].tv_sec = ref.st_mtime;
                ts[0].tv_nsec = ts[1].tv_nsec = 0;
                break;
            } else if (*o == 'd' && i + 1 < argc && argv[i + 1][0] == '@'
                       && parse_count(argv[i + 1] + 1, &seconds)) {
                i++;
                ts[0].tv_sec = ts[1].tv_sec = seconds;
                ts[0].tv_nsec = ts[1].tv_nsec = 0;
                break;
            } else {
                usage("[-acm] [-r file | -d @seconds] file...");
            }
        }
    }
    if (i == argc)
        usage("[-acm] [-r file | -d @seconds] file...");
    if (which == 1)
        ts[1].tv_nsec = UTIME_OMIT;
    if (which == 2)
        ts[0].tv_nsec = UTIME_OMIT;
    for (; i < argc; i++) {
        if (!utimensat(AT_FDCWD, argv[i], ts, 0))
            continue;
        if (errno == ENOENT) {
            int fd;
            if (!create)
                continue;
            fd = open(argv[i], O_WRONLY | O_CREAT, 0666);
            if (fd >= 0) {
                int r = futimens(fd, ts);
                close(fd);
                if (!r)
                    continue;
            }
        }
        warn_errno(argv[i]);
        status = 1;
    }
    return status;
}
