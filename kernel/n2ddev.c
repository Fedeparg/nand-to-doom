/* Drivers for the N2D devices (docs/contracts/MACHINE.md section 4): disk,
 * framebuffer, input events, audio. On other machines the device files exist
 * but opening them gives -ENODEV. */
#include "vfs.h"
#include "blk.h"
#include "proc.h"

static u32 blk_reg(u32 r) { return dev_va(N2D_BLK_BASE + r); }
static int has(u32 feature) { return (machine.features & feature) != 0; }

/* ---- disk ---- */

u32 blk_sectors(void) { return has(N2D_FEAT_BLK) ? mmio_r32(blk_reg(N2D_BLK_CAPACITY)) : 0; }

static int blk_cmd(u32 cmd)
{
    mmio_w32(blk_reg(N2D_BLK_CMD), cmd);
    return (mmio_r32(blk_reg(N2D_BLK_STATUS)) & N2D_BLK_STATUS_ERROR) ? -N2D_EIO : 0;
}

/* The device wants word accesses and this machine traps on misaligned ones:
 * other buffers go through a bounce sector (the kernel is not preemptible). */
static u32 bounce[N2D_SECTOR_SIZE / 4];

int blk_read(u32 sector, void *buf)
{
    u32 *p = ((u32)buf & 3) ? bounce : buf, i;
    int r;
    if (!has(N2D_FEAT_BLK)) return -N2D_ENODEV;
    mmio_w32(blk_reg(N2D_BLK_SECTOR), sector);
    r = blk_cmd(N2D_BLK_CMD_READ);
    if (r < 0) return r;
    for (i = 0; i < N2D_SECTOR_SIZE / 4; i++) p[i] = mmio_r32(blk_reg(N2D_BLK_BUFFER + 4 * i));
    if (p == bounce) memcpy(buf, bounce, N2D_SECTOR_SIZE);
    return 0;
}

int blk_write(u32 sector, const void *buf)
{
    const u32 *p = buf;
    u32 i;
    if (!has(N2D_FEAT_BLK)) return -N2D_ENODEV;
    if ((u32)buf & 3) {
        memcpy(bounce, buf, N2D_SECTOR_SIZE);
        p = bounce;
    }
    for (i = 0; i < N2D_SECTOR_SIZE / 4; i++) mmio_w32(blk_reg(N2D_BLK_BUFFER + 4 * i), p[i]);
    mmio_w32(blk_reg(N2D_BLK_SECTOR), sector);
    return blk_cmd(N2D_BLK_CMD_WRITE);
}

int blk_flush(void) { return has(N2D_FEAT_BLK) ? blk_cmd(N2D_BLK_CMD_FLUSH) : -N2D_ENODEV; }

static u32 disk_size(void)
{
    u32 s = blk_sectors();
    return s >= 0x400000 ? 0x7fffffffu : s * N2D_SECTOR_SIZE;       /* st_size is 32 bits */
}

static int disk_open(struct file *f)
{
    (void)f;
    return blk_sectors() ? 0 : -N2D_ENODEV;
}

static int disk_io(struct file *f, u32 ubuf, u32 n, int write)
{
    u32 sec[N2D_SECTOR_SIZE / 4], done = 0, total = blk_sectors();
    int r = 0;

    while (done < n) {
        u32 s = f->pos / N2D_SECTOR_SIZE, so = f->pos % N2D_SECTOR_SIZE;
        u32 c = min_u32(n - done, N2D_SECTOR_SIZE - so);
        if (done >= 32768 && so == 0 && s % 64 == 0) {
            if (breathe() < 0) break;
            if (f->pos / N2D_SECTOR_SIZE != s) break;       /* somebody else moved it */
        }
        if (s >= total) {
            r = write ? -N2D_ENOSPC : 0;
            break;
        }
        if (!write || c < N2D_SECTOR_SIZE) {
            r = blk_read(s, sec);
            if (r < 0) break;
        }
        if (write) {
            r = copy_from_user((u8 *)sec + so, ubuf + done, c);
            if (r == 0) r = blk_write(s, sec);
        } else {
            r = copy_to_user(ubuf + done, (u8 *)sec + so, c);
        }
        if (r < 0) break;
        f->pos += c;
        done += c;
    }
    return done ? (int)done : r;
}

static int disk_read(struct file *f, u32 ubuf, u32 n) { return disk_io(f, ubuf, n, 0); }
static int disk_write(struct file *f, u32 ubuf, u32 n) { return disk_io(f, ubuf, n, 1); }
static void disk_release(struct file *f)
{
    if ((f->flags & N2D_O_ACCMODE) != N2D_O_RDONLY) blk_flush();
}

/* ---- framebuffer ---- */

static u32 fb_reg(u32 r) { return dev_va(N2D_FB_BASE + r); }

static int fb_open(struct file *f)
{
    (void)f;
    return has(N2D_FEAT_FB) ? 0 : -N2D_ENODEV;
}

static u32 fb_size(void)
{
    if (!has(N2D_FEAT_FB)) return 0;
    return mmio_r32(fb_reg(N2D_FB_WIDTH)) * mmio_r32(fb_reg(N2D_FB_HEIGHT)) * 4;
}

/* GETMODE/SETMODE take a pointer to { u32 width, height }. */
static int fb_ioctl(struct file *f, u32 cmd, u32 arg)
{
    u32 m[2];

    (void)f;
    switch (cmd) {
    case N2D_IOC_FB_GETMODE:
        m[0] = mmio_r32(fb_reg(N2D_FB_WIDTH));
        m[1] = mmio_r32(fb_reg(N2D_FB_HEIGHT));
        return copy_to_user(arg, m, sizeof m);
    case N2D_IOC_FB_SETMODE:
        if (copy_from_user(m, arg, sizeof m) < 0) return -N2D_EFAULT;
        if (m[0] == 0 || m[0] > N2D_FB_MAX_WIDTH || m[0] % 8 || m[1] == 0 || m[1] > N2D_FB_MAX_HEIGHT || m[1] % 2)
            return -N2D_EINVAL;
        mmio_w32(fb_reg(N2D_FB_WIDTH), m[0]);
        mmio_w32(fb_reg(N2D_FB_HEIGHT), m[1]);
        return 0;
    case N2D_IOC_FB_PRESENT:
        mmio_w32(fb_reg(N2D_FB_PRESENT), 1);
        return 0;
    default:
        return -N2D_ENOTTY;
    }
}

static int fb_mmap(struct file *f, u32 off, u32 len, u32 *phys)
{
    (void)f;
    if (off >= N2D_FBMEM_SIZE || len > N2D_FBMEM_SIZE - off) return -N2D_EINVAL;
    *phys = N2D_FBMEM_BASE + off;
    return 0;
}

static int fb_write(struct file *f, u32 ubuf, u32 n)
{
    u32 size = fb_size();
    if (f->pos >= size) return n ? -N2D_ENOSPC : 0;
    n = min_u32(n, size - f->pos);
    if (copy_from_user((void *)(KFB_BASE + f->pos), ubuf, n) < 0) return -N2D_EFAULT;
    f->pos += n;
    return (int)n;
}

static int fb_read(struct file *f, u32 ubuf, u32 n)
{
    u32 size = fb_size();
    if (f->pos >= size) return 0;
    n = min_u32(n, size - f->pos);
    if (copy_to_user(ubuf, (const void *)(KFB_BASE + f->pos), n) < 0) return -N2D_EFAULT;
    f->pos += n;
    return (int)n;
}

/* ---- input ---- */

#define EVQ 1024u               /* power of two */
static u32 evq[EVQ], ev_head, ev_tail;

static u32 input_reg(u32 r) { return dev_va(N2D_INPUT_BASE + r); }

static void input_irq(void)
{
    while (mmio_r32(input_reg(N2D_INPUT_COUNT))) {
        u32 e = mmio_r32(input_reg(N2D_INPUT_POP));
        random_stir(e ^ (u32)time_now());
        if (ev_tail - ev_head < EVQ) evq[ev_tail++ % EVQ] = e;
    }
    wakeup(evq);
    poll_notify();
}

static int input_open(struct file *f)
{
    (void)f;
    return has(N2D_FEAT_INPUT) ? 0 : -N2D_ENODEV;
}

static int input_read(struct file *f, u32 ubuf, u32 n)
{
    u32 done = 0;
    int r;

    if (n < 4) return -N2D_EINVAL;
    while (ev_head == ev_tail) {
        if (f->flags & N2D_O_NONBLOCK) return -N2D_EAGAIN;
        r = sleep_on(evq);
        if (r < 0) return r;
    }
    while (n - done >= 4 && ev_head != ev_tail) {
        if (copy_to_user(ubuf + done, &evq[ev_head % EVQ], 4) < 0) return done ? (int)done : -N2D_EFAULT;
        ev_head++;
        done += 4;
    }
    return (int)done;
}

static u32 input_poll(struct file *f)
{
    (void)f;
    return ev_head != ev_tail ? N2D_POLLIN : 0;
}

/* ---- audio ---- */

static u32 audio_reg(u32 r) { return dev_va(N2D_AUDIO_BASE + r); }
static int audio_chan;
#define AUDIO_LOW (N2D_AUDIO_FIFO_FRAMES / 2)

/* The interrupt is level triggered (LEVEL < WATERMARK): enabled only while
 * somebody waits for room. */
static void audio_arm(void)
{
    mmio_w32(audio_reg(N2D_AUDIO_WATERMARK), AUDIO_LOW);
    mmio_w32(audio_reg(N2D_AUDIO_CTRL), 1);
}

static void audio_irq(void)
{
    mmio_w32(audio_reg(N2D_AUDIO_CTRL), 0);
    wakeup(&audio_chan);
    poll_notify();
}

static u32 audio_room(void) { return N2D_AUDIO_FIFO_FRAMES - mmio_r32(audio_reg(N2D_AUDIO_LEVEL)); }

static int audio_open(struct file *f)
{
    (void)f;
    return has(N2D_FEAT_AUDIO) ? 0 : -N2D_ENODEV;
}

static int audio_write(struct file *f, u32 ubuf, u32 n)
{
    u32 b[64], done = 0, i;
    int r = 0;

    if (n % 4) return -N2D_EINVAL;
    while (done < n) {
        u32 c = min_u32(min_u32((n - done) / 4, audio_room()), ARRAY_LEN(b));
        if (c == 0) {
            if (f->flags & N2D_O_NONBLOCK) {
                r = -N2D_EAGAIN;
                break;
            }
            audio_arm();
            r = sleep_on(&audio_chan);
            if (r < 0) break;
            continue;
        }
        r = copy_from_user(b, ubuf + done, c * 4);
        if (r < 0) break;
        for (i = 0; i < c; i++) mmio_w32(audio_reg(N2D_AUDIO_PUSH), b[i]);
        done += c * 4;
    }
    return done ? (int)done : r;
}

/* SETRATE takes the rate as its argument; LEVEL returns the queued frames. */
static int audio_ioctl(struct file *f, u32 cmd, u32 arg)
{
    (void)f;
    switch (cmd) {
    case N2D_IOC_AUDIO_SETRATE:
        if (arg != 11025 && arg != 22050 && arg != 44100) return -N2D_EINVAL;
        mmio_w32(audio_reg(N2D_AUDIO_RATE), arg);
        return 0;
    case N2D_IOC_AUDIO_LEVEL:
        return (int)mmio_r32(audio_reg(N2D_AUDIO_LEVEL));
    default:
        return -N2D_ENOTTY;
    }
}

static u32 audio_poll(struct file *f)
{
    (void)f;
    if (audio_room() > AUDIO_LOW) return N2D_POLLOUT;
    audio_arm();
    return 0;
}

/* ---- registration ---- */

static const struct fileops disk_ops = {
    .read = disk_read, .write = disk_write, .release = disk_release, .seekable = 1
};
static const struct fileops fb_ops = {
    .read = fb_read, .write = fb_write, .ioctl = fb_ioctl, .mmap = fb_mmap, .seekable = 1
};
static const struct fileops input_ops = { .read = input_read, .poll = input_poll };
static const struct fileops audio_ops = { .write = audio_write, .ioctl = audio_ioctl, .poll = audio_poll };

static const struct device devices[] = {
    { "disk0", N2D_S_IFBLK | 0600, &disk_ops, disk_open, disk_size },
    { "fb0", N2D_S_IFCHR | 0666, &fb_ops, fb_open, fb_size },
    { "input", N2D_S_IFCHR | 0666, &input_ops, input_open, NULL },
    { "audio", N2D_S_IFCHR | 0666, &audio_ops, audio_open, NULL }
};

void n2ddev_register(void)
{
    u32 i;
    for (i = 0; i < ARRAY_LEN(devices); i++) device_register(&devices[i]);
    if (has(N2D_FEAT_INPUT)) {
        irq_register(N2D_IRQ_INPUT, input_irq);
        mmio_w32(input_reg(N2D_INPUT_CTRL), 1);
    }
    if (has(N2D_FEAT_AUDIO)) irq_register(N2D_IRQ_AUDIO, audio_irq);
}
