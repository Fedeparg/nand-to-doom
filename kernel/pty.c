/* Pseudo-terminals: a terminal whose keyboard and screen are a descriptor (the
 * master). SYS_openpty gives both ends; there are no names in /dev. */
#include "proc.h"
#include "tty.h"

#define OBUF 8192u

struct pty {
    struct tty tty;             /* first: a struct tty of ours is a struct pty */
    u8 *obuf;                   /* written by programs, not yet read by the master */
    u32 head, len;
    u32 slaves;                 /* open files of the terminal side */
    int master;                 /* is open */
};

static void pty_free(struct pty *p)
{
    kfree(p->obuf);
    kfree(p);
}

static void out_put(struct pty *p, u8 c)
{
    if (p->len < OBUF) p->obuf[(p->head + p->len++) % OBUF] = c;
}

/* As on the console, every newline is sent as CR LF. */
static void out_char(struct pty *p, u8 c)
{
    if (c == '\n') out_put(p, '\r');
    out_put(p, c);
}

static void out_changed(struct pty *p)
{
    wakeup(&p->obuf);
    poll_notify();
}

static void pty_echo(struct tty *t, const char *s, u32 n)
{
    struct pty *p = (struct pty *)t;
    while (n--) out_char(p, (u8)*s++);
    out_changed(p);
}

/* ---- terminal side ---- */

static int slave_write(struct file *f, u32 ubuf, u32 n)
{
    struct pty *p = f->priv;
    u8 b[128];
    u32 done = 0, told = 0, i;
    int r = 0;

    while (done < n) {
        u32 c = min_u32(min_u32(n - done, (OBUF - p->len) / 2), sizeof b);
        if (!p->master) {
            r = -N2D_EIO;
            break;
        }
        if (c == 0) {
            if (f->flags & N2D_O_NONBLOCK) {
                r = -N2D_EAGAIN;
                break;
            }
            /* Only news is told: other writers wait on the same channel, and
             * waking each other in turn they would never sleep. */
            if (done != told) out_changed(p);
            told = done;
            r = sleep_on(&p->obuf);
            if (r < 0) break;
            continue;
        }
        r = copy_from_user(b, ubuf + done, c);
        if (r < 0) break;
        for (i = 0; i < c; i++) out_char(p, b[i]);
        done += c;
    }
    if (done) out_changed(p);
    return done ? (int)done : r;
}

static u32 slave_poll(struct file *f)
{
    struct pty *p = f->priv;
    if (!p->master) return N2D_POLLIN | N2D_POLLHUP;
    return tty_pollin(&p->tty) | (OBUF - p->len >= OBUF / 4 ? N2D_POLLOUT : 0u);
}

static void slave_release(struct file *f)
{
    struct pty *p = f->priv;
    p->slaves--;
    if (p->master) out_changed(p);
    else if (p->slaves == 0) pty_free(p);
}

static const struct fileops slave_ops = {
    .read = tty_read, .write = slave_write, .ioctl = tty_ioctl, .poll = slave_poll, .release = slave_release
};

int pty_reopen(struct file *f, struct tty *t)
{
    f->ops = &slave_ops;
    f->priv = t;
    ((struct pty *)t)->slaves++;
    return 0;
}

/* ---- master ---- */

static int master_read(struct file *f, u32 ubuf, u32 n)
{
    struct pty *p = f->priv;
    u32 done = 0;

    if (n == 0) return 0;
    while (p->len == 0) {
        int r;
        if (p->slaves == 0) return 0;
        if (f->flags & N2D_O_NONBLOCK) return -N2D_EAGAIN;
        r = sleep_on(&p->obuf);
        if (r < 0) return r;
    }
    while (done < n && p->len) {
        u32 c = min_u32(min_u32(n - done, p->len), OBUF - p->head);
        if (copy_to_user(ubuf + done, p->obuf + p->head, c) < 0) return done ? (int)done : -N2D_EFAULT;
        p->head = (p->head + c) % OBUF;
        p->len -= c;
        done += c;
    }
    out_changed(p);
    return (int)done;
}

static int master_write(struct file *f, u32 ubuf, u32 n)
{
    struct pty *p = f->priv;
    u32 done;

    for (done = 0; done < n; done++) {
        char c;
        int r;
        if (done && done % 1024 == 0 && breathe() < 0) return (int)done;        /* ^U and the like fill nothing */
        r = copy_from_user(&c, ubuf + done, 1);
        if (r == 0 && p->slaves == 0) r = -N2D_EIO;
        while (r == 0 && !tty_room(&p->tty, c)) {
            if (f->flags & N2D_O_NONBLOCK) r = -N2D_EAGAIN;
            else r = sleep_on(&p->tty);
        }
        if (r < 0) return done ? (int)done : r;
        tty_input(&p->tty, c);
    }
    return (int)n;
}

static u32 master_poll(struct file *f)
{
    struct pty *p = f->priv;
    return (p->len ? N2D_POLLIN : 0u) | (p->slaves == 0 ? N2D_POLLHUP : 0u) |
           (tty_room(&p->tty, 0) ? N2D_POLLOUT : 0u);
}

/* Not the controlling terminal of the program that shows it. */
static int master_ioctl(struct file *f, u32 cmd, u32 arg)
{
    return cmd == N2D_IOC_TTY_CONTROL ? -N2D_EINVAL : tty_ioctl(f, cmd, arg);
}

static void master_release(struct file *f)
{
    struct pty *p = f->priv;
    p->master = 0;
    tty_hangup(&p->tty);
    if (p->slaves == 0) pty_free(p);
    else out_changed(p);
}

static const struct fileops master_ops = {
    .read = master_read, .write = master_write, .ioctl = master_ioctl, .poll = master_poll, .release = master_release
};

/* ufds: int[2], master and terminal. usize: u32[2] {columns, rows}, or 0 for 80x25. */
int sys_openpty_k(u32 ufds, u32 usize)
{
    struct pty *p = kzalloc(sizeof *p);
    struct file *m, *s;
    int fds[2], r;

    if (!p) return -N2D_ENOMEM;
    p->tty.out = pty_echo;
    p->tty.size[0] = 80;
    p->tty.size[1] = 25;
    p->obuf = vm_available() > OBUF / PAGE_SIZE ? kmalloc(OBUF) : NULL;
    m = p->obuf ? file_alloc(&master_ops, N2D_O_RDWR) : NULL;
    if (!m) {
        r = p->obuf ? -N2D_ENFILE : -N2D_ENOMEM;
        pty_free(p);
        return r;
    }
    m->priv = p;
    p->master = 1;
    s = file_alloc(&slave_ops, N2D_O_RDWR);
    if (!s) {
        file_close(m);
        return -N2D_ENFILE;
    }
    s->priv = p;
    p->slaves = 1;
    fds[0] = fd_install(m, 0, 0);
    if (fds[0] < 0) {
        file_close(s);
        return fds[0];
    }
    fds[1] = fd_install(s, 0, 0);
    if (fds[1] < 0) {
        sys_close_k((u32)fds[0]);
        return fds[1];
    }
    r = usize ? tty_ioctl(m, N2D_IOC_TTY_SETSIZE, usize) : 0;
    if (r == 0) r = copy_to_user(ufds, fds, sizeof fds);
    if (r < 0) {
        sys_close_k((u32)fds[0]);
        sys_close_k((u32)fds[1]);
    }
    return r;
}
