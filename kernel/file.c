/* Open files, descriptors, pipes, poll. */
#include "vfs.h"
#include "proc.h"

#define NFILE_MAX 1024
static u32 nfiles;
static int poll_chan;

struct file *file_alloc(const struct fileops *ops, u32 flags)
{
    struct file *f;
    if (nfiles >= NFILE_MAX || !(f = kzalloc(sizeof *f))) return NULL;
    nfiles++;
    f->ref = 1;
    f->ops = ops;
    f->flags = flags;
    return f;
}

/* Undo file_alloc for a file that was never set up. */
static void file_discard(struct file *f)
{
    if (!f) return;
    kfree(f);
    nfiles--;
}

struct file *file_ref(struct file *f)
{
    f->ref++;
    return f;
}

void file_close(struct file *f)
{
    KASSERT(f->ref > 0);
    if (--f->ref) return;
    if (f->ops->release) f->ops->release(f);
    if (f->inode) inode_put(f->inode);
    kfree(f);
    nfiles--;
}

struct file *fd_get(u32 fd) { return fd < NOFILE ? cur->fd[fd].file : NULL; }

int fd_install(struct file *f, u32 cloexec, u32 from)
{
    u32 i;
    for (i = from; i < NOFILE; i++)
        if (!cur->fd[i].file) {
            cur->fd[i].file = f;
            cur->fd[i].flags = cloexec ? FD_CLOEXEC_FLAG : 0;
            return (int)i;
        }
    file_close(f);
    return -N2D_EMFILE;
}

static void fd_drop(u32 fd)
{
    struct file *f = cur->fd[fd].file;
    cur->fd[fd].file = NULL;
    cur->fd[fd].flags = 0;
    if (f) file_close(f);
}

void fds_close_on_exec(void)
{
    u32 i;
    for (i = 0; i < NOFILE; i++)
        if (cur->fd[i].file && (cur->fd[i].flags & FD_CLOEXEC_FLAG)) fd_drop(i);
}

int sys_close_k(u32 fd)
{
    if (!fd_get(fd)) return -N2D_EBADF;
    fd_drop(fd);
    return 0;
}

int sys_dup_k(u32 fd)
{
    struct file *f = fd_get(fd);
    return f ? fd_install(file_ref(f), 0, 0) : -N2D_EBADF;
}

int sys_dup3_k(u32 fd, u32 nfd, u32 flags)
{
    struct file *f = fd_get(fd);
    if (flags & ~(u32)N2D_O_CLOEXEC) return -N2D_EINVAL;
    if (!f || nfd >= NOFILE) return -N2D_EBADF;
    if (fd == nfd) return -N2D_EINVAL;
    file_ref(f);
    fd_drop(nfd);
    cur->fd[nfd].file = f;
    cur->fd[nfd].flags = flags ? FD_CLOEXEC_FLAG : 0;
    return (int)nfd;
}

int sys_fcntl_k(u32 fd, u32 cmd, u32 arg)
{
    struct file *f = fd_get(fd);
    const u32 settable = N2D_O_APPEND | N2D_O_NONBLOCK;

    if (!f) return -N2D_EBADF;
    switch (cmd) {
    case N2D_F_DUPFD:
        return arg >= NOFILE ? -N2D_EINVAL : fd_install(file_ref(f), 0, arg);
    case N2D_F_GETFD:
        return (int)cur->fd[fd].flags;
    case N2D_F_SETFD:
        cur->fd[fd].flags = arg & FD_CLOEXEC_FLAG;
        return 0;
    case N2D_F_GETFL:
        return (int)f->flags;
    case N2D_F_SETFL:
        f->flags = (f->flags & ~settable) | (arg & settable);
        return 0;
    default:
        return -N2D_EINVAL;
    }
}

#define IO_MAX 0x7ffff000u

int sys_read_k(u32 fd, u32 ubuf, u32 n)
{
    struct file *f = fd_get(fd);
    if (!f || (f->flags & N2D_O_ACCMODE) == N2D_O_WRONLY) return -N2D_EBADF;
    if (!f->ops->read) return -N2D_EINVAL;
    n = min_u32(n, IO_MAX);
    if (!user_range_ok(ubuf, n)) return -N2D_EFAULT;
    return f->ops->read(f, ubuf, n);
}

int sys_write_k(u32 fd, u32 ubuf, u32 n)
{
    struct file *f = fd_get(fd);
    if (!f || (f->flags & N2D_O_ACCMODE) == N2D_O_RDONLY) return -N2D_EBADF;
    if (!f->ops->write) return -N2D_EINVAL;
    n = min_u32(n, IO_MAX);
    if (!user_range_ok(ubuf, n)) return -N2D_EFAULT;
    return f->ops->write(f, ubuf, n);
}

int sys_lseek_k(u32 fd, int off, u32 whence)
{
    struct file *f = fd_get(fd);
    u32 base, size;
    s64 pos;

    if (!f) return -N2D_EBADF;
    if (!f->inode || !f->ops->seekable) return -N2D_ESPIPE;
    size = f->inode->size;
    if ((f->inode->mode & N2D_S_IFMT) != N2D_S_IFREG) {
        const struct device *d = device_get(f->inode->rdev);
        if ((f->inode->mode & N2D_S_IFMT) != N2D_S_IFDIR && d && d->size) size = d->size();
    }
    switch (whence) {
    case N2D_SEEK_SET: base = 0; break;
    case N2D_SEEK_CUR: base = f->pos; break;
    case N2D_SEEK_END: base = size; break;
    default: return -N2D_EINVAL;
    }
    pos = (s64)base + off;
    if (pos < 0 || pos > 0x7fffffff) return -N2D_EINVAL;
    f->pos = (u32)pos;
    return (int)f->pos;
}

int sys_ioctl_k(u32 fd, u32 cmd, u32 arg)
{
    struct file *f = fd_get(fd);
    if (!f) return -N2D_EBADF;
    return f->ops->ioctl ? f->ops->ioctl(f, cmd, arg) : -N2D_ENOTTY;
}

/* ---- pipes ---- */

#define PIPE_SIZE 16384u
#define PIPE_ATOMIC 4096u

struct pipe {
    u8 *buf;
    u32 head, len;              /* first byte, bytes stored */
    u32 readers, writers;
};

static void pipe_changed(struct pipe *p)
{
    wakeup(p);
    poll_notify();
}

static int pipe_read(struct file *f, u32 ubuf, u32 n)
{
    struct pipe *p = f->priv;
    u32 done = 0;
    int r;

    if (n == 0) return 0;
    while (p->len == 0) {
        if (p->writers == 0) return 0;
        if (f->flags & N2D_O_NONBLOCK) return -N2D_EAGAIN;
        r = sleep_on(p);
        if (r < 0) return r;
    }
    while (done < n && p->len) {
        u32 c = min_u32(min_u32(n - done, p->len), PIPE_SIZE - p->head);
        r = copy_to_user(ubuf + done, p->buf + p->head, c);
        if (r < 0) {
            if (!done) return r;
            break;
        }
        p->head = (p->head + c) % PIPE_SIZE;
        p->len -= c;
        done += c;
    }
    pipe_changed(p);
    return (int)done;
}

static int pipe_write(struct file *f, u32 ubuf, u32 n)
{
    struct pipe *p = f->priv;
    u32 done = 0, told = 0;
    int r = 0;

    while (done < n) {
        u32 room = PIPE_SIZE - p->len, tail, c;
        if (p->readers == 0) {
            sig_send(cur, N2D_SIGPIPE);
            r = -N2D_EPIPE;
            break;
        }
        if (room == 0 || (n <= PIPE_ATOMIC && room < n)) {
            if (f->flags & N2D_O_NONBLOCK) {
                r = -N2D_EAGAIN;
                break;
            }
            /* Let the reader make room. Once for what was written: waking the
             * other writers again and again, they and we would never sleep. */
            if (done != told) pipe_changed(p);
            told = done;
            r = sleep_on(p);
            if (r < 0) break;
            continue;
        }
        tail = (p->head + p->len) % PIPE_SIZE;
        c = min_u32(min_u32(n - done, room), PIPE_SIZE - tail);
        r = copy_from_user(p->buf + tail, ubuf + done, c);
        if (r < 0) break;
        p->len += c;
        done += c;
    }
    if (done) pipe_changed(p);
    return done ? (int)done : r;
}

static u32 pipe_poll_r(struct file *f)
{
    struct pipe *p = f->priv;
    return (p->len ? N2D_POLLIN : 0u) | (p->writers == 0 ? N2D_POLLHUP : 0u);
}

static u32 pipe_poll_w(struct file *f)
{
    struct pipe *p = f->priv;
    if (p->readers == 0) return N2D_POLLERR;
    return PIPE_SIZE - p->len >= PIPE_ATOMIC ? N2D_POLLOUT : 0;
}

static void pipe_put(struct pipe *p)
{
    pipe_changed(p);
    if (p->readers == 0 && p->writers == 0) {
        kfree(p->buf);
        kfree(p);
    }
}

static void pipe_release_r(struct file *f)
{
    struct pipe *p = f->priv;
    p->readers = 0;
    pipe_put(p);
}

static void pipe_release_w(struct file *f)
{
    struct pipe *p = f->priv;
    p->writers = 0;
    pipe_put(p);
}

static const struct fileops pipe_r_ops = { .read = pipe_read, .poll = pipe_poll_r, .release = pipe_release_r };
static const struct fileops pipe_w_ops = { .write = pipe_write, .poll = pipe_poll_w, .release = pipe_release_w };

int sys_pipe2_k(u32 ufds, u32 flags)
{
    struct pipe *p;
    struct file *r, *w;
    int fds[2], err;

    if (flags & ~(u32)(N2D_O_CLOEXEC | N2D_O_NONBLOCK)) return -N2D_EINVAL;
    p = kzalloc(sizeof *p);
    if (!p) return -N2D_ENOMEM;
    p->buf = vm_available() >= PIPE_SIZE / PAGE_SIZE ? kmalloc(PIPE_SIZE) : NULL;
    if (!p->buf) {
        kfree(p);
        return -N2D_ENOMEM;
    }
    r = file_alloc(&pipe_r_ops, N2D_O_RDONLY | (flags & N2D_O_NONBLOCK));
    w = file_alloc(&pipe_w_ops, N2D_O_WRONLY | (flags & N2D_O_NONBLOCK));
    if (!r || !w) {
        file_discard(r);
        file_discard(w);
        kfree(p->buf);
        kfree(p);
        return -N2D_ENFILE;
    }
    r->priv = w->priv = p;
    p->readers = p->writers = 1;
    fds[0] = fd_install(r, flags & N2D_O_CLOEXEC, 0);
    if (fds[0] < 0) {
        file_close(w);
        return fds[0];
    }
    fds[1] = fd_install(w, flags & N2D_O_CLOEXEC, 0);
    if (fds[1] < 0) {
        fd_drop((u32)fds[0]);
        return fds[1];
    }
    err = copy_to_user(ufds, fds, sizeof fds);
    if (err < 0) {
        fd_drop((u32)fds[0]);
        fd_drop((u32)fds[1]);
    }
    return err;
}

/* ---- poll ---- */

/* All pollers share one channel and look again when anything changes: with a
 * handful of processes that is cheaper than per-file wait lists. */
void poll_notify(void) { wakeup(&poll_chan); }

#define POLL_MAX 256

int sys_poll_k(u32 ufds, u32 nfds, int timeout)
{
    struct n2d_pollfd *p = NULL;
    u64 deadline = 0;
    u32 bytes = nfds * (u32)sizeof *p, i;
    int r = 0, expired = 0;

    if (nfds > POLL_MAX) return -N2D_EINVAL;
    if (nfds) {
        p = kmalloc(bytes);
        if (!p) return -N2D_ENOMEM;
        r = copy_from_user(p, ufds, bytes);
        if (r < 0) goto out;
    }
    if (timeout > 0) deadline = time_now() + ms_to_ticks((u32)timeout);
    for (;;) {
        int ready = 0;
        for (i = 0; i < nfds; i++) {
            u32 ev = 0;
            if (p[i].fd >= 0) {
                struct file *f = fd_get((u32)p[i].fd);
                if (!f) ev = N2D_POLLNVAL;
                else {
                    ev = f->ops->poll ? f->ops->poll(f) : (N2D_POLLIN | N2D_POLLOUT);
                    ev &= (u32)(u16)p[i].events | N2D_POLLERR | N2D_POLLHUP;
                }
            }
            p[i].revents = (short)ev;
            if (ev) ready++;
        }
        if (ready || timeout == 0 || expired) {
            r = ready;
            break;
        }
        r = timeout < 0 ? sleep_on(&poll_chan) : sleep_until(&poll_chan, deadline);
        if (r == -N2D_ETIMEDOUT) expired = 1;
        else if (r < 0) goto out;
    }
    if (nfds && copy_to_user(ufds, p, bytes) < 0) r = -N2D_EFAULT;
out:
    kfree(p);
    return r;
}
