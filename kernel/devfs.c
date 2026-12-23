/* The device table and the flat file system that shows it under /dev. */
#include "vfs.h"

#define NDEV 16
static const struct device *devs[NDEV];
static u32 ndevs;

int device_register(const struct device *d)
{
    KASSERT(ndevs < NDEV);
    devs[ndevs] = d;
    return (int)ndevs++;
}

const struct device *device_get(u32 rdev) { return rdev < ndevs ? devs[rdev] : NULL; }

/* inode 1 is the directory, inode 2+n is device n */
static int dev_load(struct inode *ip)
{
    if (ip->ino == 1) {
        ip->mode = N2D_S_IFDIR | 0755;
        ip->nlink = 2;
    } else {
        ip->rdev = ip->ino - 2;
        ip->mode = devs[ip->rdev]->mode;
        ip->nlink = 1;
    }
    ip->atime = ip->mtime = ip->ctime = (s64)machine.rtc_boot;
    return 0;
}

static int dev_lookup(struct inode *dir, const char *name, u32 len, u32 *ino)
{
    u32 i;
    (void)dir;
    for (i = 0; i < ndevs; i++)
        if (str_len(devs[i]->name) == len && !memcmp(devs[i]->name, name, len)) {
            *ino = i + 2;
            return 0;
        }
    return -N2D_ENOENT;
}

static int dev_readdir(struct inode *dir, u32 *cookie, struct vdirent *de)
{
    (void)dir;
    if (*cookie >= ndevs) return 0;
    de->ino = *cookie + 2;
    de->mode = devs[*cookie]->mode;
    str_copy(de->name, devs[*cookie]->name, sizeof de->name);
    ++*cookie;
    return 1;
}

static const struct fsops dev_ops = {
    .name = "devfs", .load = dev_load, .lookup = dev_lookup, .readdir = dev_readdir
};

struct super *devfs_create(void)
{
    struct super *sb = kzalloc(sizeof *sb);
    if (!sb) panic("devfs: no memory");
    sb->ops = &dev_ops;
    sb->root_ino = 1;
    return sb;
}
