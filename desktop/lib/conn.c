#include "wmproto.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

void conn_init(struct conn *c, int fd)
{
    memset(c, 0, sizeof *c);
    c->fd = fd;
    fcntl(fd, F_SETFL, O_NONBLOCK);
}

void conn_free(struct conn *c)
{
    if (c->fd >= 0) close(c->fd);
    free(c->in);
    free(c->out);
    memset(c, 0, sizeof *c);
    c->fd = -1;
    c->dead = 1;
}

static int reserve(char **buf, int *cap, int need)
{
    int n = *cap ? *cap : 1024;
    char *p;
    if (need <= *cap) return 1;
    while (n < need) n *= 2;
    p = realloc(*buf, (size_t)n);
    if (!p) return 0;
    *buf = p;
    *cap = n;
    return 1;
}

void conn_flush(struct conn *c)
{
    while (c->out_len > 0 && !c->dead) {
        long n = (long)write(c->fd, c->out, (size_t)c->out_len);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno != EAGAIN) c->dead = 1;
            return;
        }
        c->out_len -= (int)n;
        memmove(c->out, c->out + n, (size_t)c->out_len);
    }
}

void conn_send(struct conn *c, int type, int win, int a, int b, int x, int d, int e, const void *payload, int len)
{
    struct wmsg m;
    if (c->dead) return;
    m.type = type;
    m.win = win;
    m.a = a;
    m.b = b;
    m.c = x;
    m.d = d;
    m.e = e;
    m.len = len;
    if (!reserve(&c->out, &c->out_cap, c->out_len + (int)sizeof m + len)) {
        c->dead = 1;
        return;
    }
    memcpy(c->out + c->out_len, &m, sizeof m);
    if (len) memcpy(c->out + c->out_len + sizeof m, payload, (size_t)len);
    c->out_len += (int)sizeof m + len;
    conn_flush(c);
}

/* Drop the message last returned. */
static void consume(struct conn *c)
{
    if (!c->used) return;
    if (c->used < c->in_len) c->in[c->used] = c->kept;
    c->in_len -= c->used;
    memmove(c->in, c->in + c->used, (size_t)c->in_len);
    c->used = 0;
}

int conn_fill(struct conn *c)
{
    consume(c);
    while (!c->dead) {
        long n;
        if (!reserve(&c->in, &c->in_cap, c->in_len + 4096)) {
            c->dead = 1;
            break;
        }
        n = (long)read(c->fd, c->in + c->in_len, (size_t)(c->in_cap - c->in_len - 1));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno == EAGAIN) return 0;
        if (n <= 0) {
            c->dead = 1;
            break;
        }
        c->in_len += (int)n;
        if (c->in_len > 2 * WM_MAX_PAYLOAD) return 0;   /* let the caller take some out first */
    }
    return -1;
}

int conn_next(struct conn *c, struct wmsg *m, char **payload)
{
    int total;

    consume(c);
    if (c->in_len < (int)sizeof *m) return 0;
    memcpy(m, c->in, sizeof *m);
    if (m->len < 0 || m->len > WM_MAX_PAYLOAD) {
        c->dead = 1;
        return 0;
    }
    total = (int)sizeof *m + m->len;
    if (c->in_len < total) return 0;
    c->used = total;
    c->kept = c->in[total];     /* conn_fill leaves room for this byte */
    c->in[total] = 0;
    *payload = c->in + sizeof *m;
    return 1;
}

int wm_connect(void)
{
    struct sockaddr_un a;
    const char *name = getenv("N2D_DISPLAY");
    int fd = socket(AF_LOCAL, SOCK_STREAM, 0);

    if (fd < 0) return -1;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_LOCAL;
    strncpy(a.sun_path, name && *name ? name : WM_SOCKET, sizeof a.sun_path - 1);
    if (connect(fd, (const struct sockaddr *)&a, sizeof a) < 0) {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    return fd;
}
