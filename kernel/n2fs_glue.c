/* Adapter: mounts the n2fs library (fs/) in the VFS, on the disk's file-system
 * region. The library's inode numbers are ours; its hold/release pair is tied
 * to the life of the in-memory inode. */
#include "n2fs.h"

#include "blk.h"
#include "vfs.h"

struct super *n2fs_probe(void);

static struct n2fs *fs_of(struct super *sb) { return sb->priv; }

/* ---- port: disk, memory, clock ---- */

struct region { u32 first; };

static int port_read(void *ctx, u32 sector, u32 count, void *buf)
{
    const struct region *g = ctx;
    u32 i;
    for (i = 0; i < count; i++) {
        int r = blk_read(g->first + sector + i, (u8 *)buf + i * N2D_SECTOR_SIZE);
        if (r < 0) return r;
    }
    return 0;
}

static int port_write(void *ctx, u32 sector, u32 count, const void *buf)
{
    const struct region *g = ctx;
    u32 i;
    for (i = 0; i < count; i++) {
        int r = blk_write(g->first + sector + i, (const u8 *)buf + i * N2D_SECTOR_SIZE);
        if (r < 0) return r;
    }
    return 0;
}

static int port_flush(void *ctx)
{
    (void)ctx;
    return blk_flush();
}

static void *port_alloc(void *ctx, size_t size)
{
    (void)ctx;
    return kmalloc((u32)size);
}

static void port_free(void *ctx, void *p)
{
    (void)ctx;
    kfree(p);
}

static int64_t port_now(void *ctx)
{
    (void)ctx;
    return time_unix();
}

/* ---- write-back ----
 * Changes are committed a few seconds after the first one, besides fsync and
 * sync. The timer runs in interrupt context, which is safe: interrupts are
 * only taken in user mode or where a process sleeps, yields or ends, and the
 * library does none of that. */

#define WRITEBACK_MS 5000u
static struct ktimer writeback;

static void writeback_run(void *arg)
{
    int r = n2fs_sync(arg);
    if (r < 0) kprintf("n2fs: write-back failed: %d\n", r);
}

static void mark_dirty(struct super *sb)
{
    if (writeback.active) return;
    writeback.fn = writeback_run;
    writeback.arg = fs_of(sb);
    timer_start(&writeback, time_now() + ms_to_ticks(WRITEBACK_MS));
}

/* ---- operations ---- */

static int refresh(struct inode *ip)
{
    struct n2fs_attr a;
    int r = n2fs_getattr(fs_of(ip->sb), ip->ino, &a);
    if (r < 0) return r;
    ip->mode = a.mode;
    ip->nlink = a.nlink;
    ip->size = (u32)a.size;
    ip->blocks = a.blocks * (N2FS_BLOCK_SIZE / N2D_SECTOR_SIZE);
    ip->rdev = a.rdev;
    ip->atime = a.atime;
    ip->mtime = a.mtime;
    ip->ctime = a.ctime;
    return 0;
}

static int g_load(struct inode *ip)
{
    int r = n2fs_hold(fs_of(ip->sb), ip->ino);
    if (r < 0) return r;
    r = refresh(ip);
    if (r < 0) n2fs_release(fs_of(ip->sb), ip->ino);
    return r;
}

static void g_evict(struct inode *ip)
{
    if (ip->nlink == 0) mark_dirty(ip->sb);     /* the release frees the storage */
    n2fs_release(fs_of(ip->sb), ip->ino);
}

static int g_lookup(struct inode *dir, const char *name, u32 len, u32 *ino)
{
    return n2fs_lookup(fs_of(dir->sb), dir->ino, name, len, ino);
}

static int g_create(struct inode *dir, const char *name, u32 len, u32 mode, u32 *ino)
{
    struct n2fs *fs = fs_of(dir->sb);
    int r = (mode & N2D_S_IFMT) == N2D_S_IFDIR
                ? n2fs_mkdir(fs, dir->ino, name, len, mode & 07777, 0, 0, ino)
                : n2fs_create(fs, dir->ino, name, len, mode, 0, 0, 0, ino);
    if (r < 0) return r;
    mark_dirty(dir->sb);
    return refresh(dir);
}

static int g_unlink(struct inode *dir, const char *name, u32 len, struct inode *victim)
{
    struct n2fs *fs = fs_of(dir->sb);
    int r = (victim->mode & N2D_S_IFMT) == N2D_S_IFDIR ? n2fs_rmdir(fs, dir->ino, name, len)
                                                       : n2fs_unlink(fs, dir->ino, name, len);
    if (r < 0) return r;
    mark_dirty(dir->sb);
    refresh(victim);
    return refresh(dir);
}

static int g_rename(struct inode *od, const char *on, u32 ol, struct inode *nd, const char *nn, u32 nl,
                    struct inode *moved, struct inode *victim)
{
    int r = n2fs_rename(fs_of(od->sb), od->ino, on, ol, nd->ino, nn, nl);
    if (r < 0) return r;
    mark_dirty(od->sb);
    refresh(moved);
    if (victim) refresh(victim);
    refresh(od);
    return refresh(nd);
}

static int g_readdir(struct inode *dir, u32 *cookie, struct vdirent *de)
{
    static struct n2fs_dirent d;        /* the kernel is not preemptible */
    int r;
    do {
        r = n2fs_readdir(fs_of(dir->sb), dir->ino, cookie, &d);
        if (r <= 0) return r;
    } while (str_eq(d.name, ".") || str_eq(d.name, ".."));
    de->ino = d.ino;
    de->mode = (u32)d.type << 12;
    str_copy(de->name, d.name, sizeof de->name);
    return 1;
}

static int g_read(struct inode *ip, u32 off, void *buf, u32 n)
{
    return n2fs_read(fs_of(ip->sb), ip->ino, off, buf, n);
}

static int g_write(struct inode *ip, u32 off, const void *buf, u32 n)
{
    int r = n2fs_write(fs_of(ip->sb), ip->ino, off, buf, n);
    if (r > 0) {
        mark_dirty(ip->sb);
        refresh(ip);
    }
    return r;
}

static int g_truncate(struct inode *ip, u32 size)
{
    int r = n2fs_truncate(fs_of(ip->sb), ip->ino, size);
    if (r < 0) return r;
    mark_dirty(ip->sb);
    return refresh(ip);
}

static int g_sync(struct super *sb, struct inode *ip)
{
    return ip ? n2fs_fsync(fs_of(sb), ip->ino) : n2fs_sync(fs_of(sb));
}

static int g_link(struct inode *dir, const char *name, u32 len, struct inode *target)
{
    int r = n2fs_link(fs_of(dir->sb), target->ino, dir->ino, name, len);
    if (r < 0) return r;
    mark_dirty(dir->sb);
    refresh(target);
    return refresh(dir);
}

static int g_setattr(struct inode *ip, u32 mask, u32 mode, s64 atime, s64 mtime)
{
    struct n2fs_attr a;
    int r;
    memset(&a, 0, sizeof a);
    a.mode = mode;
    a.atime = atime;
    a.mtime = mtime;
    r = n2fs_setattr(fs_of(ip->sb), ip->ino, &a,            /* ATTR_* are N2FS_SET_* */
                     mask);
    if (r < 0) return r;
    mark_dirty(ip->sb);
    return refresh(ip);
}

static int g_statfs(struct super *sb, struct n2d_statfs *out)
{
    struct n2fs_statfs s;
    int r = n2fs_statfs(fs_of(sb), &s);
    if (r < 0) return r;
    out->f_bsize = s.block_size;
    out->f_blocks = s.total_blocks;
    out->f_bfree = s.free_blocks;
    out->f_files = s.total_inodes;
    out->f_ffree = s.free_inodes;
    out->f_namemax = s.name_max;
    return 0;
}

static const struct fsops n2fs_ops = {
    .name = "n2fs", .load = g_load, .evict = g_evict, .lookup = g_lookup, .create = g_create,
    .unlink = g_unlink, .rename = g_rename, .readdir = g_readdir, .read = g_read,
    .write = g_write, .truncate = g_truncate, .sync = g_sync,
    .link = g_link, .setattr = g_setattr, .statfs = g_statfs
};

#define FS_CACHE_BLOCKS 1024u           /* 4 MiB */

/* The file system described by the boot header, or NULL without one. */
struct super *n2fs_probe(void)
{
    static struct region region;
    struct n2fs_port port;
    struct n2fs_mount_opts opts;
    struct super *sb;
    struct n2fs *fs;
    u32 h[N2D_SECTOR_SIZE / 4];
    int r;

    if (blk_sectors() == 0 || blk_read(0, h) < 0 || memcmp(h, "N2DDISK1", 8)) return NULL;
    if (h[5] == 0 || h[4] >= blk_sectors() || h[5] > blk_sectors() - h[4]) return NULL;
    region.first = h[4];
    memset(&port, 0, sizeof port);
    port.ctx = &region;
    port.sectors = h[5];
    port.read = port_read;
    port.write = port_write;
    port.flush = port_flush;
    port.alloc = port_alloc;
    port.free = port_free;
    port.now = port_now;
    memset(&opts, 0, sizeof opts);
    opts.cache_blocks = FS_CACHE_BLOCKS;
    r = n2fs_mount(&port, &opts, &fs);
    if (r < 0) {
        kprintf("n2fs: no usable file system on the disk (%d)\n", r);
        return NULL;
    }
    sb = kzalloc(sizeof *sb);
    if (!sb) panic("n2fs: no memory");
    sb->ops = &n2fs_ops;
    sb->priv = fs;
    sb->root_ino = N2FS_ROOT_INO;
    sb->counts_blocks = 1;
    return sb;
}
