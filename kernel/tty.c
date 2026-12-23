/* Terminal line discipline: editing, echo, signals. One struct tty per terminal. */
#include "proc.h"
#include "tty.h"

#define CTRL(c) ((c) & 31)
#define TTY_EOF 0x100           /* ring entry marking ^D */

static void ring_put(struct tty *t, u16 c)
{
    if (t->r_tail - t->r_head < TTY_RING) t->ring[t->r_tail++ % TTY_RING] = c;
}

static void readable(struct tty *t)
{
    wakeup(t);
    poll_notify();
}

/* All of the line or, if nobody has read for long, nothing: half of it would run
 * into the next one. */
static void commit_line(struct tty *t)
{
    u32 i;
    if (TTY_RING - (t->r_tail - t->r_head) < t->line_len) t->line_len = 0;
    for (i = 0; i < t->line_len; i++) ring_put(t, (u8)t->line[i]);
    t->line_len = 0;
    readable(t);
}

static int echo_on(struct tty *t) { return !(t->mode & N2D_TTY_NOECHO); }

static void erase_one(struct tty *t)            /* a character: in UTF-8, up to four bytes */
{
    u32 n = 1;
    if (t->line_len == 0) return;
    while (n < 4 && n < t->line_len && ((u8)t->line[t->line_len - n] & 0xc0) == 0x80) n++;
    if (((u8)t->line[t->line_len - n] & 0xc0) != 0xc0) n = 1;     /* not UTF-8 */
    t->line_len -= n;
    if (echo_on(t)) t->out(t, "\b \b", 3);
}

static int signal_of(struct tty *t, char c)
{
    if (t->mode & N2D_TTY_RAW) return 0;
    return c == CTRL('C') ? N2D_SIGINT : c == CTRL('\\') ? N2D_SIGQUIT : 0;
}

int tty_room(struct tty *t, char c)
{
    return signal_of(t, c) || TTY_RING - (t->r_tail - t->r_head) > TTY_LINE + 1;
}

void tty_input(struct tty *t, char c)
{
    int sig = signal_of(t, c);

    if (t->mode & N2D_TTY_RAW) {
        ring_put(t, (u8)c);
        readable(t);
        if (echo_on(t)) t->out(t, &c, 1);
        return;
    }
    if (sig) {
        if (echo_on(t)) t->out(t, sig == N2D_SIGINT ? "^C\n" : "^\\\n", 3);
        t->line_len = 0;
        sig_tty(t, sig);
        return;
    }
    switch (c) {
    case CTRL('D'):
        commit_line(t);
        ring_put(t, TTY_EOF);
        return;
    case CTRL('U'):
        while (t->line_len) erase_one(t);
        return;
    case CTRL('W'):
        while (t->line_len && t->line[t->line_len - 1] == ' ') erase_one(t);
        while (t->line_len && t->line[t->line_len - 1] != ' ') erase_one(t);
        return;
    case 8:
    case 127:
        erase_one(t);
        return;
    case '\r':
        c = '\n';
        break;
    default:
        break;
    }
    if (c != '\n' && t->line_len >= TTY_LINE - 1) return;   /* full: only Enter fits */
    t->line[t->line_len++] = c;
    if (echo_on(t)) t->out(t, &c, 1);
    if (c == '\n') commit_line(t);
}

int tty_read(struct file *f, u32 ubuf, u32 n)
{
    struct tty *t = f->priv;
    u32 done = 0;

    if (n == 0) return 0;
    while (t->r_head == t->r_tail) {
        int r;
        if (t->hup) return 0;
        if (f->flags & N2D_O_NONBLOCK) return -N2D_EAGAIN;
        r = sleep_on(t);
        if (r < 0) return r;
    }
    while (t->r_head != t->r_tail) {
        u16 c = t->ring[t->r_head % TTY_RING];
        u8 b = (u8)c;
        if (c == TTY_EOF) {
            t->r_head++;
            break;
        }
        if (done == n) break;
        if (copy_to_user(ubuf + done, &b, 1) < 0) return done ? (int)done : -N2D_EFAULT;
        t->r_head++;
        done++;
        if (c == '\n' && !(t->mode & N2D_TTY_RAW)) break;
    }
    readable(t);                                /* there is room for a pty's master */
    return (int)done;
}

u32 tty_pollin(struct tty *t) { return t->r_head != t->r_tail || t->hup ? N2D_POLLIN : 0; }

int tty_ioctl(struct file *f, u32 cmd, u32 arg)
{
    struct tty *t = f->priv;
    u32 v[2];

    switch (cmd) {
    case N2D_IOC_TTY_GETMODE:
        return copy_to_user(arg, &t->mode, 4);
    case N2D_IOC_TTY_SETMODE:
        if (copy_from_user(v, arg, 4) < 0) return -N2D_EFAULT;
        if (v[0] & ~(u32)(N2D_TTY_RAW | N2D_TTY_NOECHO)) return -N2D_EINVAL;
        if ((v[0] & N2D_TTY_RAW) && t->line_len) commit_line(t);
        t->mode = v[0];
        return 0;
    case N2D_IOC_TTY_GETSIZE:                       /* columns, rows */
        return copy_to_user(arg, t->size, sizeof t->size);
    case N2D_IOC_TTY_SETSIZE:
        if (copy_from_user(v, arg, sizeof v) < 0) return -N2D_EFAULT;
        if (v[0] == 0 || v[1] == 0 || v[0] > 1000 || v[1] > 1000) return -N2D_EINVAL;
        if (v[0] == t->size[0] && v[1] == t->size[1]) return 0;
        t->size[0] = v[0];
        t->size[1] = v[1];
        sig_tty(t, N2D_SIGWINCH);
        return 0;
    case N2D_IOC_TTY_CONTROL:
        if (arg && t->hup) return -N2D_EIO;
        cur->tty = arg ? t : NULL;
        return 0;
    default:
        return -N2D_ENOTTY;
    }
}

void tty_hangup(struct tty *t)
{
    u32 i;

    t->hup = 1;
    sig_tty(t, N2D_SIGHUP);
    for (i = 0; i < NPROC; i++)
        if (procs[i].tty == t) procs[i].tty = NULL;
    readable(t);
}
