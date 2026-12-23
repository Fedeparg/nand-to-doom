/* The calls of our system that Linux does not have, for tests on the host.
 *
 * A shared memory object is a file in the directory $N2D_DISPLAY.fds. Passing
 * its descriptor renames it to PID-NUMBER, and the server, which can ask the
 * socket for the PID at the other end, opens the lowest number of it. */
#include "compat.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pty.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

static const char *dir(void)
{
    static char d[200];
    snprintf(d, sizeof d, "%s.fds", getenv("N2D_DISPLAY"));
    return d;
}

int shm_create(size_t len)
{
    static int n;
    char name[300];
    int fd;
    snprintf(name, sizeof name, "%s/new-%d-%d", dir(), (int)getpid(), n++);
    fd = open(name, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0 && ftruncate(fd, (off_t)len) < 0) return -1;
    return fd;
}

int sendfd(int sock, int fd)
{
    static int n;
    char link[40], from[300], to[300];
    long len;
    (void)sock;
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    len = readlink(link, from, sizeof from - 1);
    if (len < 0) return -1;
    from[len] = 0;
    snprintf(to, sizeof to, "%s/%d-%06d", dir(), (int)getpid(), n++);
    return rename(from, to);
}

int recvfd(int sock)
{
    struct ucred who;
    socklen_t size = sizeof who;
    char prefix[20], name[280] = "", path[600];
    DIR *d;
    struct dirent *e;
    int fd;

    if (getsockopt(sock, SOL_SOCKET, SO_PEERCRED, &who, &size) < 0) return -1;
    snprintf(prefix, sizeof prefix, "%d-", (int)who.pid);
    d = opendir(dir());
    if (!d) return -1;
    while ((e = readdir(d)) != NULL)
        if (!strncmp(e->d_name, prefix, strlen(prefix)) && (!*name || strcmp(e->d_name, name) < 0)) strcpy(name, e->d_name);
    closedir(d);
    if (!*name) {
        errno = EAGAIN;
        return -1;
    }
    snprintf(path, sizeof path, "%s/%s", dir(), name);
    fd = open(path, O_RDWR | O_CLOEXEC);
    unlink(path);
    return fd;
}

int openpty_n2d(int fds[2], const unsigned int size[2])
{
    struct winsize ws;
    memset(&ws, 0, sizeof ws);
    ws.ws_col = (unsigned short)(size ? size[0] : 80);
    ws.ws_row = (unsigned short)(size ? size[1] : 25);
    if (openpty(&fds[0], &fds[1], NULL, NULL, &ws) < 0) return -1;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    return 0;
}

int tty_control(int fd, int on)
{
    if (!on) return 0;
    setsid();
    return ioctl(fd, TIOCSCTTY, 0);
}
