/* tee [-ai] [file...] */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#include "util.h"

int main(int argc, char **argv)
{
    int i = 1, flags = O_WRONLY | O_CREAT | O_TRUNC, status = 0, n = 1, k;
    int fds[32];
    char tmp[4096];

    progname = "tee";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "-a"))
            flags = O_WRONLY | O_CREAT | O_APPEND;
        else if (!strcmp(argv[i], "-i"))
            signal(SIGINT, SIG_IGN);
        else
            usage("[-ai] [file...]");
    }
    fds[0] = 1;
    for (; i < argc && n < 32; i++) {
        fds[n] = open(argv[i], flags, 0666);
        if (fds[n] < 0) {
            warn_errno(argv[i]);
            status = 1;
        } else {
            n++;
        }
    }
    for (;;) {
        ssize_t r = read(0, tmp, sizeof tmp);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return r ? 1 : status;
        for (k = 0; k < n; k++)
            if (write_all(fds[k], tmp, (size_t)r))
                status = 1;
    }
}
