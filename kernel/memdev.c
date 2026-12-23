/* /dev/null, /dev/zero, /dev/random and /dev/kstat (kernel counters as text). */
#include "vfs.h"
#include "proc.h"
#include "vm.h"

static int null_read(struct file *f, u32 ubuf, u32 n)
{
    (void)f; (void)ubuf; (void)n;
    return 0;
}

static int sink_write(struct file *f, u32 ubuf, u32 n)
{
    (void)f; (void)ubuf;
    return (int)n;
}

static int zero_read(struct file *f, u32 ubuf, u32 n)
{
    u32 done, c;
    (void)f;
    for (done = 0; done < n; done += c) {
        c = min_u32(n - done, 65536);
        if (done && breathe() < 0) break;
        if (zero_user(ubuf + done, c) < 0) return -N2D_EFAULT;
    }
    return (int)done;
}

int random_to_user(u32 ubuf, u32 n)
{
    u8 b[256];
    u32 done = 0;
    while (done < n) {
        u32 c = min_u32(n - done, sizeof b);
        if (done && done % 4096 == 0 && breathe() < 0) break;
        random_bytes(b, c);
        if (copy_to_user(ubuf + done, b, c) < 0) return done ? (int)done : -N2D_EFAULT;
        done += c;
    }
    return (int)done;
}

static int random_read(struct file *f, u32 ubuf, u32 n)
{
    (void)f;
    return random_to_user(ubuf, n);
}

static int kstat_read(struct file *f, u32 ubuf, u32 n)
{
    char b[256];
    u32 len = (u32)ksnprintf(b, sizeof b,
        "pages_total %u\npages_free %u\npages_available %u\npages_committed %u\nprocs %u\nn2d %u\nhz %u\n",
        page_total_count(), page_free_count(), vm_available(), vm_committed(), proc_count(),
        machine.n2d, machine.hz);
    if (f->pos >= len) return 0;
    n = min_u32(n, len - f->pos);
    if (copy_to_user(ubuf, b + f->pos, n) < 0) return -N2D_EFAULT;
    f->pos += n;
    return (int)n;
}

static u32 eat_stack(u32 n)
{
    volatile u32 a[64];
    a[n % 64] = n;
    return n == 0xffffffffu ? 0 : eat_stack(n + 1) + a[n % 64];
}

/* Deliberate crashes, so that the panic paths can be tested. */
static int kstat_write(struct file *f, u32 ubuf, u32 n)
{
    char b[16];

    (void)f;
    if (n == 0 || n >= sizeof b) return -N2D_EINVAL;
    if (copy_from_user(b, ubuf, n) < 0) return -N2D_EFAULT;
    b[b[n - 1] == '\n' ? n - 1 : n] = 0;
    if (str_eq(b, "panic")) panic("requested by pid %d", cur->pid);
    if (str_eq(b, "fault")) mmio_w32(0xfffffff0u, 1);
    if (str_eq(b, "overflow")) return (int)eat_stack(0);
    return -N2D_EINVAL;
}

static const struct fileops null_ops = { .read = null_read, .write = sink_write };
static const struct fileops zero_ops = { .read = zero_read, .write = sink_write };
static const struct fileops random_ops = { .read = random_read, .write = sink_write };
static const struct fileops kstat_ops = { .read = kstat_read, .write = kstat_write, .seekable = 1 };

static const struct device devices[] = {
    { "null", N2D_S_IFCHR | 0666, &null_ops, NULL, NULL },
    { "zero", N2D_S_IFCHR | 0666, &zero_ops, NULL, NULL },
    { "random", N2D_S_IFCHR | 0666, &random_ops, NULL, NULL },
    { "kstat", N2D_S_IFCHR | 0644, &kstat_ops, NULL, NULL }
};

void memdev_register(void)
{
    u32 i;
    for (i = 0; i < ARRAY_LEN(devices); i++) device_register(&devices[i]);
}
