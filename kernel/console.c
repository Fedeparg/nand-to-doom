/* UART driver, kernel messages, machine control, and the console device. */
#include "proc.h"
#include "tty.h"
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

/* ---- /dev/console: the terminal (tty.c) on the UART ---- */

static struct tty console;

static void con_out(struct tty *t, const char *s, u32 n)
{
    (void)t;
    kputs_raw(s, n);
}

static void uart_irq(void)
{
    while (mmio_r8(uart + UART_LSR) & 1) {
        char c = (char)mmio_r8(uart + UART_RBR);
        random_stir((u32)time_now() ^ (u8)c);
        tty_input(&console, c);
    }
}

void console_init(void)
{
    console.out = con_out;
    console.size[0] = 80;
    console.size[1] = 25;
    mmio_w8(uart + UART_FCR, 1);
    irq_register(N2D_IRQ_UART, uart_irq);
    mmio_w8(uart + UART_IER, 1);
}

/* Becomes the controlling terminal of a process that has none. */
static int con_open(struct file *f)
{
    f->priv = &console;
    if (!cur->tty) cur->tty = &console;
    return 0;
}

static int con_write(struct file *f, u32 ubuf, u32 n)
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

static u32 con_poll(struct file *f) { return N2D_POLLOUT | tty_pollin(f->priv); }

static const struct fileops con_ops = {
    .read = tty_read, .write = con_write, .ioctl = tty_ioctl, .poll = con_poll
};

/* /dev/tty: whatever the controlling terminal of the process is. */
static int ctty_open(struct file *f)
{
    if (!cur->tty) return -N2D_ENXIO;
    if (cur->tty != &console) return pty_reopen(f, cur->tty);
    f->ops = &con_ops;
    f->priv = &console;
    return 0;
}

static const struct device tty_devs[] = {
    { "console", N2D_S_IFCHR | 0666, &con_ops, con_open, NULL },
    { "tty", N2D_S_IFCHR | 0666, &con_ops, ctty_open, NULL }
};

void console_register(void)
{
    device_register(&tty_devs[0]);
    device_register(&tty_devs[1]);
}
