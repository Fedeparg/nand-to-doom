/* cat [-n] [file...] */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "util.h"

int main(int argc, char **argv)
{
    int i = 1, number = 0, status = 0, start = 1;
    unsigned long line = 1;

    progname = "cat";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        if (!strcmp(argv[i], "-n"))
            number = 1;
        else if (strcmp(argv[i], "-u"))
            usage("[-nu] [file...]");
    }
    do {
        const char *name = i < argc ? argv[i] : "-";
        int fd = strcmp(name, "-") ? open(name, O_RDONLY) : 0;
        char tmp[4096];

        if (fd < 0) {
            warn_errno(name);
            status = 1;
            continue;
        }
        for (;;) {
            ssize_t r = read(fd, tmp, sizeof tmp), k;
            if (r < 0 && errno == EINTR)
                continue;
            if (r < 0) {
                warn_errno(name);
                status = 1;
            }
            if (r <= 0)
                break;
            if (!number) {
                if (write_all(1, tmp, (size_t)r)) {
                    warn_errno("write");
                    return 1;
                }
                continue;
            }
            for (k = 0; k < r; k++) {
                if (start)
                    printf("%6lu\t", line++);
                putchar(tmp[k]);
                start = tmp[k] == '\n';
            }
        }
        if (fd)
            close(fd);
    } while (++i < argc);
    return finish_output(status);
}
