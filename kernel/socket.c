/* Socket system calls. AF_LOCAL goes to local.c. AF_INET: descriptors, user copies and blocking, on top of
 * whatever stack registered itself. Without one every call is -ENOSYS. */
#include "net_if.h"
#include "proc.h"
#include "vfs.h"

static const struct netstack *net;

void net_register(const struct netstack *ops) { net = ops; }

void sock_wakeup(struct ksock *s)
{
    wakeup(s);
    poll_notify();
}

#define SOCK_CHUNK PAGE_SIZE    /* streams, and everything sent, go by the page */

static const struct fileops stream_ops, dgram_ops;

static int get_sock(u32 fd, struct file **f)
{
    if (!net) return -N2D_ENOSYS;
    *f = fd_get(fd);
    if (!*f) return -N2D_EBADF;
    return (*f)->ops == &stream_ops || (*f)->ops == &dgram_ops ? 0 : -N2D_ENOTSOCK;
}

static struct file *get_local(u32 fd)
{
    struct file *f = fd_get(fd);
    return f && is_local(f) ? f : NULL;
}

static int get_addr(u32 uaddr, u32 len, struct n2d_sockaddr_in *a)
{
    if (len < sizeof *a) return -N2D_EINVAL;
    if (copy_from_user(a, uaddr, sizeof *a) < 0) return -N2D_EFAULT;
    return a->sin_family == N2D_AF_INET ? 0 : -N2D_EAFNOSUPPORT;
}

static int put_addr(u32 uaddr, u32 ulen, const struct n2d_sockaddr_in *a)
{
    u32 len, full = sizeof *a;
    if (!uaddr) return 0;
    if (copy_from_user(&len, ulen, 4) < 0) return -N2D_EFAULT;
    if (copy_to_user(uaddr, a, min_u32(len, full)) < 0) return -N2D_EFAULT;
    return copy_to_user(ulen, &full, 4);
}

/* Wait after -EAGAIN; 0 = try again. */
static int wait_sock(struct file *f)
{
    if (f->flags & N2D_O_NONBLOCK) return -N2D_EAGAIN;
    return sleep_on(f->priv);
}

static int new_file(struct ksock *s, const struct fileops *ops)
{
    struct file *f = file_alloc(ops, N2D_O_RDWR);
    if (!f) {
        net->close(s);
        return -N2D_ENFILE;
    }
    f->priv = s;
    return fd_install(f, 0, 0);
}

int sys_socket_k(u32 domain, u32 type, u32 proto)
{
    struct ksock *s;
    int r;

    (void)proto;
    if (domain == N2D_AF_LOCAL) return local_socket(type);
    if (!net) return -N2D_ENOSYS;
    if (domain != N2D_AF_INET) return -N2D_EAFNOSUPPORT;
    if (type != N2D_SOCK_STREAM && type != N2D_SOCK_DGRAM) return -N2D_EPROTONOSUPPORT;
    r = net->open((int)type, &s);
    return r < 0 ? r : new_file(s, type == N2D_SOCK_DGRAM ? &dgram_ops : &stream_ops);
}

int sys_bind_k(u32 fd, u32 uaddr, u32 len)
{
    struct file *f;
    struct n2d_sockaddr_in a;
    int r;
    if ((f = get_local(fd)) != NULL) return local_bind(f, uaddr, len);
    r = get_sock(fd, &f);
    if (r == 0) r = get_addr(uaddr, len, &a);
    return r < 0 ? r : net->bind(f->priv, &a);
}

int sys_listen_k(u32 fd, int backlog)
{
    struct file *f;
    int r;
    if ((f = get_local(fd)) != NULL) return local_listen(f, backlog);
    r = get_sock(fd, &f);
    return r < 0 ? r : net->listen(f->priv, backlog);
}

int sys_accept_k(u32 fd, u32 uaddr, u32 ulen)
{
    struct file *f;
    struct ksock *s;
    struct n2d_sockaddr_in a;
    int r, nfd;

    if ((f = get_local(fd)) != NULL) return local_accept(f);
    r = get_sock(fd, &f);
    if (r < 0) return r;
    memset(&a, 0, sizeof a);
    while ((r = net->accept(f->priv, &s, &a)) == -N2D_EAGAIN) {
        r = wait_sock(f);
        if (r < 0) return r;
    }
    if (r < 0) return r;
    nfd = new_file(s, &stream_ops);
    if (nfd >= 0) {
        r = put_addr(uaddr, ulen, &a);
        if (r < 0) {
            sys_close_k((u32)nfd);
            return r;
        }
    }
    return nfd;
}

int sys_connect_k(u32 fd, u32 uaddr, u32 len)
{
    struct file *f;
    struct n2d_sockaddr_in a;
    int r;

    if ((f = get_local(fd)) != NULL) return local_connect(f, uaddr, len);
    r = get_sock(fd, &f);
    if (r == 0) r = get_addr(uaddr, len, &a);
    if (r < 0) return r;
    while ((r = net->connect(f->priv, &a)) == -N2D_EAGAIN) {
        if (f->flags & N2D_O_NONBLOCK) return -N2D_EINPROGRESS;
        r = sleep_on(f->priv);
        if (r < 0) return r;
    }
    return r;
}

int sys_getname_k(u32 fd, u32 uaddr, u32 ulen, int peer)
{
    struct file *f;
    struct n2d_sockaddr_in a;
    int r = get_sock(fd, &f);

    if (r < 0) return r;
    memset(&a, 0, sizeof a);
    r = net->getname(f->priv, peer, &a);
    if (r < 0) return r;
    return uaddr ? put_addr(uaddr, ulen, &a) : -N2D_EFAULT;
}

static int do_send(struct file *f, u32 ubuf, u32 n, const struct n2d_sockaddr_in *to)
{
    u32 done = 0;
    int r = 0;
    char *b;

    if (!user_range_ok(ubuf, n)) return -N2D_EFAULT;
    b = kmalloc(SOCK_CHUNK);
    if (!b) return -N2D_ENOMEM;
    do {
        u32 c = min_u32(n - done, SOCK_CHUNK);
        r = copy_from_user(b, ubuf + done, c);
        if (r < 0) break;
        while ((r = net->send(f->priv, b, c, to)) == -N2D_EAGAIN) {
            if (f->flags & N2D_O_NONBLOCK) r = -N2D_EAGAIN;
            else r = sleep_on(f->priv);
            if (r < 0) break;
        }
        if (r <= 0) break;
        done += (u32)r;
    } while (done < n);
    kfree(b);
    if (r == -N2D_EPIPE) sig_send(cur, N2D_SIGPIPE);
    return done ? (int)done : r;
}

/* A datagram goes to the program whole, whatever its length, through a buffer of one page: a larger one might
 * not be found for hours, and all that time poll() would say that there is something to read. What lies beyond
 * the first page is copied while the stack still has it. Nothing here sleeps, so it is the same datagram. */
static int do_recv(struct file *f, u32 ubuf, u32 n, struct n2d_sockaddr_in *from)
{
    u32 cap = min_u32(n, SOCK_CHUNK), done = SOCK_CHUNK;
    char *b;
    int r, bad = 0;

    if (!user_range_ok(ubuf, n)) return -N2D_EFAULT;
    for (;;) {
        b = kmalloc(SOCK_CHUNK);
        if (!b) return -N2D_ENOMEM;
        if (f->ops == &dgram_ops) {
            for (; !bad && done < n; done += (u32)r) {
                r = net->peek(f->priv, done, b, min_u32(n - done, SOCK_CHUNK));
                if (r <= 0) break;
                bad = copy_to_user(ubuf + done, b, (u32)r) < 0;
            }
        }
        r = net->recv(f->priv, b, cap, from);
        if (r != -N2D_EAGAIN) break;
        kfree(b);                       /* a sleeper keeps no buffer */
        r = wait_sock(f);
        if (r < 0) return r;
    }
    if (r > 0 && (bad || copy_to_user(ubuf, b, (u32)r) < 0)) r = -N2D_EFAULT;
    kfree(b);
    return r == (int)SOCK_CHUNK ? (int)done : r;
}

int sys_sendto_k(u32 fd, u32 ubuf, u32 n, u32 flags, u32 uaddr, u32 len)
{
    struct file *f;
    struct n2d_sockaddr_in a;
    int r;

    if (!flags && !uaddr && get_local(fd)) return sys_write_k(fd, ubuf, n);
    r = get_sock(fd, &f);
    if (r == 0 && flags) r = -N2D_EINVAL;
    if (r == 0 && uaddr) r = get_addr(uaddr, len, &a);
    return r < 0 ? r : do_send(f, ubuf, n, uaddr ? &a : NULL);
}

int sys_recvfrom_k(u32 fd, u32 ubuf, u32 n, u32 flags, u32 uaddr, u32 ulen)
{
    struct file *f;
    struct n2d_sockaddr_in a;
    int r, e;

    if (!flags && !uaddr && get_local(fd)) return sys_read_k(fd, ubuf, n);
    r = get_sock(fd, &f);
    if (r == 0 && flags) r = -N2D_EINVAL;
    if (r < 0) return r;
    memset(&a, 0, sizeof a);
    r = do_recv(f, ubuf, n, &a);
    if (r >= 0 && uaddr && (e = put_addr(uaddr, ulen, &a)) < 0) return e;
    return r;
}

int sys_setsockopt_k(u32 fd, int level, int name, u32 uval, u32 len)
{
    struct file *f;
    int v, r = get_sock(fd, &f);

    if (r < 0) return r;
    if (len < 4) return -N2D_EINVAL;
    if (copy_from_user(&v, uval, 4) < 0) return -N2D_EFAULT;
    return net->setopt(f->priv, level, name, v);
}

int sys_getsockopt_k(u32 fd, int level, int name, u32 uval, u32 ulen)
{
    struct file *f;
    u32 len;
    int v = 0, r = get_sock(fd, &f);

    if (r < 0) return r;
    if (copy_from_user(&len, ulen, 4) < 0) return -N2D_EFAULT;
    if (len < 4) return -N2D_EINVAL;
    len = 4;
    r = net->getopt(f->priv, level, name, &v);
    if (r < 0) return r;
    if (copy_to_user(uval, &v, 4) < 0 || copy_to_user(ulen, &len, 4) < 0) return -N2D_EFAULT;
    return 0;
}

int sys_shutdown_k(u32 fd, int how)
{
    struct file *f;
    int r = get_sock(fd, &f);
    if (r < 0) return r;
    if (how < N2D_SHUT_RD || how > N2D_SHUT_RDWR) return -N2D_EINVAL;
    return net->shutdown(f->priv, how);
}

static int sock_read(struct file *f, u32 ubuf, u32 n) { return do_recv(f, ubuf, n, NULL); }
static int sock_write(struct file *f, u32 ubuf, u32 n) { return do_send(f, ubuf, n, NULL); }
static u32 sock_poll(struct file *f) { return net->poll(f->priv); }
static void sock_release(struct file *f) { net->close(f->priv); }

static const struct fileops stream_ops = {
    .read = sock_read, .write = sock_write, .poll = sock_poll, .release = sock_release
};
static const struct fileops dgram_ops = {       /* the same: do_recv tells them apart */
    .read = sock_read, .write = sock_write, .poll = sock_poll, .release = sock_release
};
