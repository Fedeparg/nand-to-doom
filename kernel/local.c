/* Local stream sockets (AF_LOCAL): a byte stream between two processes of this
 * machine, which can also carry descriptors. Names are a flat space of their
 * own, not files. Works without a network stack. */
#include "net_if.h"
#include "proc.h"
#include "vfs.h"

#define LBUF 16384u
#define LATOMIC 4096u           /* writable: at least this much room */
#define LFILES 8u               /* descriptors on their way */
#define BACKLOG_MAX 16

enum { L_NEW, L_BOUND, L_LISTEN, L_OPEN };

struct local {
    int state;
    struct n2d_sockaddr_un name;
    struct local *next;         /* all listeners, or the queue of a listener */
    struct local *waiting;      /* listener: accepted by nobody yet, oldest first */
    u32 nwaiting, backlog;
    struct local *peer;         /* NULL once the other side is closed */
    u8 *buf;                    /* what the peer sent */
    u32 head, len;
    struct file *files[LFILES];
    u32 nfiles;
};

static struct local *listeners;
static const struct fileops local_ops;

int is_local(const struct file *f) { return f->ops == &local_ops; }

static void changed(struct local *s)
{
    wakeup(s);
    poll_notify();
}

static struct local *local_new(void)
{
    struct local *s = kzalloc(sizeof *s);
    if (!s) return NULL;
    s->buf = vm_available() > LBUF / PAGE_SIZE ? kmalloc(LBUF) : NULL;
    if (!s->buf) {
        kfree(s);
        return NULL;
    }
    return s;
}

static void local_free(struct local *s)
{
    struct local **pp, *w;

    for (pp = &listeners; *pp; pp = &(*pp)->next)
        if (*pp == s) {
            *pp = s->next;
            break;
        }
    while ((w = s->waiting) != NULL) {
        s->waiting = w->next;
        w->next = NULL;
        local_free(w);
    }
    if (s->peer) {
        s->peer->peer = NULL;
        changed(s->peer);
    }
    while (s->nfiles) file_close(s->files[--s->nfiles]);
    kfree(s->buf);
    kfree(s);
}

static int local_file(struct local *s, u32 flags)
{
    struct file *f = file_alloc(&local_ops, N2D_O_RDWR | flags);
    if (!f) {
        local_free(s);
        return -N2D_ENFILE;
    }
    f->priv = s;
    return fd_install(f, 0, 0);
}

int local_socket(u32 type)
{
    struct local *s;
    if (type != N2D_SOCK_STREAM) return -N2D_EPROTONOSUPPORT;
    s = local_new();
    return s ? local_file(s, 0) : -N2D_ENOMEM;
}

static int get_name(u32 uaddr, u32 len, struct n2d_sockaddr_un *a)
{
    if (len < sizeof *a) return -N2D_EINVAL;
    if (copy_from_user(a, uaddr, sizeof *a) < 0) return -N2D_EFAULT;
    if (a->sun_family != N2D_AF_LOCAL) return -N2D_EAFNOSUPPORT;
    a->sun_path[sizeof a->sun_path - 1] = 0;
    return a->sun_path[0] ? 0 : -N2D_EINVAL;
}

static struct local *find_listener(const char *name)
{
    struct local *s;
    for (s = listeners; s; s = s->next)
        if (str_eq(s->name.sun_path, name)) return s;
    return NULL;
}

int local_bind(struct file *f, u32 uaddr, u32 len)
{
    struct local *s = f->priv;
    struct n2d_sockaddr_un a;
    int r = get_name(uaddr, len, &a);

    if (r < 0) return r;
    if (s->state != L_NEW) return -N2D_EINVAL;
    s->name = a;
    s->state = L_BOUND;
    return 0;
}

int local_listen(struct file *f, int backlog)
{
    struct local *s = f->priv;

    if (s->state != L_BOUND) return -N2D_EINVAL;
    if (find_listener(s->name.sun_path)) return -N2D_EADDRINUSE;
    s->backlog = backlog < 1 ? 1 : backlog > BACKLOG_MAX ? BACKLOG_MAX : (u32)backlog;
    s->state = L_LISTEN;
    s->next = listeners;
    listeners = s;
    return 0;
}

/* The connection is complete at once; accept() only hands over its other end. */
int local_connect(struct file *f, u32 uaddr, u32 len)
{
    struct local *s = f->priv, *l, *other, **pp;
    struct n2d_sockaddr_un a;
    int r = get_name(uaddr, len, &a);

    if (r < 0) return r;
    if (s->state != L_NEW) return s->state == L_OPEN ? -N2D_EISCONN : -N2D_EINVAL;
    l = find_listener(a.sun_path);
    if (!l || l->nwaiting >= l->backlog) return -N2D_ECONNREFUSED;
    other = local_new();
    if (!other) return -N2D_ENOMEM;
    s->state = other->state = L_OPEN;
    s->peer = other;
    other->peer = s;
    for (pp = &l->waiting; *pp; pp = &(*pp)->next) {}
    *pp = other;
    l->nwaiting++;
    changed(l);
    return 0;
}

int local_accept(struct file *f)
{
    struct local *l = f->priv, *s;
    int r;

    if (l->state != L_LISTEN) return -N2D_EINVAL;
    while (!l->waiting) {
        if (f->flags & N2D_O_NONBLOCK) return -N2D_EAGAIN;
        r = sleep_on(l);
        if (r < 0) return r;
    }
    s = l->waiting;
    l->waiting = s->next;
    l->nwaiting--;
    s->next = NULL;
    return local_file(s, 0);
}

static int local_read(struct file *f, u32 ubuf, u32 n)
{
    struct local *s = f->priv;
    u32 done = 0;
    int r;

    if (s->state != L_OPEN) return -N2D_ENOTCONN;
    if (n == 0) return 0;
    while (s->len == 0) {
        if (!s->peer) return 0;
        if (f->flags & N2D_O_NONBLOCK) return -N2D_EAGAIN;
        r = sleep_on(s);
        if (r < 0) return r;
    }
    while (done < n && s->len) {
        u32 c = min_u32(min_u32(n - done, s->len), LBUF - s->head);
        if (copy_to_user(ubuf + done, s->buf + s->head, c) < 0) {
            if (!done) return -N2D_EFAULT;
            break;
        }
        s->head = (s->head + c) % LBUF;
        s->len -= c;
        done += c;
    }
    if (s->peer) changed(s->peer);
    return (int)done;
}

static int local_write(struct file *f, u32 ubuf, u32 n)
{
    struct local *s = f->priv, *to;
    u32 done = 0, told = 0;
    int r = 0;

    if (s->state != L_OPEN) return -N2D_ENOTCONN;
    while (done < n) {
        u32 tail, c;
        to = s->peer;
        if (!to) {
            sig_send(cur, N2D_SIGPIPE);
            r = -N2D_EPIPE;
            break;
        }
        if (to->len == LBUF) {
            if (f->flags & N2D_O_NONBLOCK) {
                r = -N2D_EAGAIN;
                break;
            }
            /* Only news is told: a peer that waits for room as well would wake
             * us in return, and neither would ever sleep. */
            if (done != told) changed(to);
            told = done;
            r = sleep_on(s);
            if (r < 0) break;
            continue;
        }
        tail = (to->head + to->len) % LBUF;
        c = min_u32(min_u32(n - done, LBUF - to->len), LBUF - tail);
        r = copy_from_user(to->buf + tail, ubuf + done, c);
        if (r < 0) break;
        to->len += c;
        done += c;
    }
    if (done && s->peer) changed(s->peer);
    return done ? (int)done : r;
}

/* Descriptors travel in a queue of their own: send one before the bytes that
 * announce it, and the receiver finds it there when it has read them. Local
 * sockets cannot be sent, so no cycle can keep files alive for ever. */
static int local_ioctl(struct file *f, u32 cmd, u32 arg)
{
    struct local *s = f->priv, *to = s->peer;
    struct file *g;
    u32 i;

    if (cmd != N2D_IOC_SENDFD && cmd != N2D_IOC_RECVFD) return -N2D_ENOTTY;
    if (s->state != L_OPEN) return -N2D_ENOTCONN;
    if (cmd == N2D_IOC_SENDFD) {
        g = fd_get(arg);
        if (!g) return -N2D_EBADF;
        if (is_local(g)) return -N2D_EINVAL;
        if (!to) return -N2D_EPIPE;
        if (to->nfiles == LFILES) return -N2D_EAGAIN;
        to->files[to->nfiles++] = file_ref(g);
        return 0;
    }
    if (s->nfiles == 0) return -N2D_EAGAIN;
    g = s->files[0];
    s->nfiles--;
    for (i = 0; i < s->nfiles; i++) s->files[i] = s->files[i + 1];
    return fd_install(g, 0, 0);
}

static u32 local_poll(struct file *f)
{
    struct local *s = f->priv;
    u32 ev = 0;

    if (s->state == L_LISTEN) return s->waiting ? N2D_POLLIN : 0;
    if (s->state != L_OPEN) return 0;
    if (s->len) ev |= N2D_POLLIN;
    if (!s->peer) return ev | N2D_POLLIN | N2D_POLLHUP;
    if (LBUF - s->peer->len >= LATOMIC) ev |= N2D_POLLOUT;
    return ev;
}

static void local_release(struct file *f) { local_free(f->priv); }

static const struct fileops local_ops = {
    .read = local_read, .write = local_write, .ioctl = local_ioctl, .poll = local_poll, .release = local_release
};
