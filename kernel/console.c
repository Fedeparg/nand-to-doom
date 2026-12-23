/* UART driver, kernel messages, machine control, and the console terminal. */
#include "proc.h"
#include "vfs.h"

#define UART_RBR 0
#define UART_IER 1
#define UART_FCR 2
#define UART_LSR 5

static u32 uart = N2D_UART_BASE;            /* physical until paging is on */
static u32 finisher = N2D_TEST_BASE;

void console_use_paging(void)
{
    uart = dev_va(N2D_UART_BASE);
    finisher = dev_va(N2D_TEST_BASE);
}

static void uart_putc(char c)
{
    while (!(mmio_r8(uart + UART_LSR) & 0x20)) {}
    mmio_w8(uart, (u8)c);
}

/* Every '\n' becomes "\r\n" on the wire. */
static void con_putc(char c)
{
    if (c == '\n') uart_putc('\r');
    uart_putc(c);
}

void kputs_raw(const char *s, u32 n)
{
    while (n--) con_putc(*s++);
}

void kvprintf(const char *fmt, const u32 *args)
{
    static char buf[512];
    u32 n = (u32)fmt_format(buf, sizeof buf, fmt, args);
    kputs_raw(buf, min_u32(n, sizeof buf - 1));
}

void machine_halt(u32 failcode)
{
    mmio_w32(finisher, failcode ? (N2D_TEST_FAIL | ((failcode & 0xffff) << 16)) : N2D_TEST_PASS);
    for (;;) cpu_wfi();
}

void machine_reset(void)
{
    mmio_w32(finisher, N2D_TEST_RESET);
    for (;;) cpu_wfi();
}

/* ---- terminal: line discipline ---- */

#define CTRL(c) ((c) & 31)
#define TTY_RING 4096u          /* power of two */
#define TTY_LINE 1024u
#define TTY_EOF 0x100           /* ring entry marking ^D */

static u16 ring[TTY_RING];
static u32 r_head, r_tail;      /* free running; tail - head = entries */
static char line[TTY_LINE];     /* being edited, not yet readable */
static u32 line_len;
static u32 mode;                /* N2D_TTY_* */

static void ring_put(u16 c)
{
    if (r_tail - r_head < TTY_RING) ring[r_tail++ % TTY_RING] = c;
}

/* All of the line or, if nobody has read for long, nothing: half of it would run
 * into the next one. */
static void commit_line(void)
{
    u32 i;
    if (TTY_RING - (r_tail - r_head) < line_len) line_len = 0;
    for (i = 0; i < line_len; i++) ring_put((u8)line[i]);
    line_len = 0;
    wakeup(ring);
    poll_notify();
}

static int echo_on(void) { return !(mode & N2D_TTY_NOECHO); }

static void erase_one(void)
{
    if (line_len == 0) return;
    line_len--;
    if (echo_on()) kputs_raw("\b \b", 3);
}

static void tty_input(char c)
{
    if (mode & N2D_TTY_RAW) {
        ring_put((u8)c);
        wakeup(ring);
        poll_notify();
        if (echo_on()) con_putc(c);
        return;
    }
    switch (c) {
    case CTRL('C'):
    case CTRL('\\'):
        if (echo_on()) kputs_raw(c == CTRL('C') ? "^C\n" : "^\\\n", 3);
        line_len = 0;
        sig_tty(c == CTRL('C') ? N2D_SIGINT : N2D_SIGQUIT);
        return;
    case CTRL('D'):
        commit_line();
        ring_put(TTY_EOF);
        return;
    case CTRL('U'):
        while (line_len) erase_one();
        return;
    case CTRL('W'):
        while (line_len && line[line_len - 1] == ' ') erase_one();
        while (line_len && line[line_len - 1] != ' ') erase_one();
        return;
    case 8:
    case 127:
        erase_one();
        return;
    case '\r':
        c = '\n';
        break;
    default:
        break;
    }
    if (c != '\n' && line_len >= TTY_LINE - 1) return;      /* full: only Enter fits */
    line[line_len++] = c;
    if (echo_on()) con_putc(c);
    if (c == '\n') commit_line();
}

static void uart_irq(void)
{
    while (mmio_r8(uart + UART_LSR) & 1) {
        char c = (char)mmio_r8(uart + UART_RBR);
        random_stir((u32)time_now() ^ (u8)c);
        tty_input(c);
    }
}

void console_init(void)
{
    mmio_w8(uart + UART_FCR, 1);
    irq_register(N2D_IRQ_UART, uart_irq);
    mmio_w8(uart + UART_IER, 1);
}

static int tty_open(struct file *f)
{
    (void)f;
    cur->has_tty = 1;
    return 0;
}

static int tty_read(struct file *f, u32 ubuf, u32 n)
{
    u32 done = 0;

    if (n == 0) return 0;
    while (r_head == r_tail) {
        int r;
        if (f->flags & N2D_O_NONBLOCK) return -N2D_EAGAIN;
        r = sleep_on(ring);
        if (r < 0) return r;
    }
    while (r_head != r_tail) {
        u16 c = ring[r_head % TTY_RING];
        u8 b = (u8)c;
        if (c == TTY_EOF) {
            r_head++;
            break;
        }
        if (done == n) break;
        if (copy_to_user(ubuf + done, &b, 1) < 0) return done ? (int)done : -N2D_EFAULT;
        r_head++;
        done++;
        if (c == '\n' && !(mode & N2D_TTY_RAW)) break;
    }
    return (int)done;
}

static int tty_write(struct file *f, u32 ubuf, u32 n)
{
    char b[128];
    u32 done = 0;

    (void)f;
    while (done < n) {
        u32 c = min_u32(n - done, sizeof b);
        if (done && done % 1024 == 0 && breathe() < 0) break;
        if (copy_from_user(b, ubuf + done, c) < 0) return done ? (int)done : -N2D_EFAULT;
        kputs_raw(b, c);
        done += c;
    }
    return (int)done;
}

static int tty_ioctl(struct file *f, u32 cmd, u32 arg)
{
    u32 v;

    (void)f;
    switch (cmd) {
    case N2D_IOC_TTY_GETMODE:
        return copy_to_user(arg, &mode, 4);
    case N2D_IOC_TTY_SETMODE:
        if (copy_from_user(&v, arg, 4) < 0) return -N2D_EFAULT;
        if (v & ~(u32)(N2D_TTY_RAW | N2D_TTY_NOECHO)) return -N2D_EINVAL;
        if ((v & N2D_TTY_RAW) && line_len) commit_line();
        mode = v;
        return 0;
    case N2D_IOC_TTY_GETSIZE:                       /* columns, rows */
        {
            static const u32 size[2] = { 80, 25 };
            return copy_to_user(arg, size, sizeof size);
        }
    default:
        return -N2D_ENOTTY;
    }
}

static u32 tty_poll(struct file *f)
{
    (void)f;
    return N2D_POLLOUT | (r_head != r_tail ? N2D_POLLIN : 0u);
}

static const struct fileops tty_ops = {
    .read = tty_read, .write = tty_write, .ioctl = tty_ioctl, .poll = tty_poll
};

static const struct device tty_dev = {
    .name = "console", .mode = N2D_S_IFCHR | 0666, .ops = &tty_ops, .open = tty_open
};

void console_register(void) { device_register(&tty_dev); }
