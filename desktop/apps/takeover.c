/* takeover PROGRAM [ARGS]: runs a program that uses the screen and the input devices directly, as
 * if there were no desktop. The desktop comes back when it ends. */
#include "../lib/wmproto.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    static struct conn c;
    struct wmsg m;
    struct pollfd p;
    char *text;
    int status = 1, fd;
    pid_t pid;

    if (argc < 2) {
        fprintf(stderr, "usage: takeover PROGRAM [ARGS]\n");
        return 2;
    }
    fd = wm_connect();
    if (fd < 0) {                       /* no desktop: nothing to take over */
        execvp(argv[1], argv + 1);
        fprintf(stderr, "takeover: %s: %s\n", argv[1], strerror(errno));
        return 127;
    }
    conn_init(&c, fd);
    conn_send(&c, C_TAKEOVER, 0, 0, 0, 0, 0, 0, NULL, 0);
    p.fd = fd;
    p.events = POLLIN;
    do {
        if (c.dead || poll(&p, 1, 10000) <= 0) {
            fprintf(stderr, "takeover: the desktop does not let go of the screen\n");
            return 1;
        }
        conn_fill(&c);
    } while (!conn_next(&c, &m, &text) || m.type != S_TAKEOVER);
    pid = fork();
    if (pid == 0) {
        execvp(argv[1], argv + 1);
        fprintf(stderr, "takeover: %s: %s\n", argv[1], strerror(errno));
        _exit(127);
    }
    if (pid > 0) waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;     /* closing the connection gives the screen back */
}
