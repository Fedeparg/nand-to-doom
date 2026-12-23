/* In-memory file system: the root until a disk file system is available, and
 * the place the initrd is unpacked to. */
#include "vfs.h"

struct rdent {
    struct rdent *next;
    u32 id;                     /* readdir cookie: increasing, never reused in a directory */
    struct rnode *node;
    char name[1];
};

struct rnode {
    u32 ino;                    /* the address of the node: unique while it exists */
    u32 mode, nlink, size;
    s64 mtime;
    u32 opens;                  /* 1 while an in-memory inode refers to it */
    /* directory */
    struct rdent *ents;         /* ordered by id */
    u32 last_id;
    /* file: page table of the contents; NULL pages are holes */
    u8 **page;
    u32 npage;                  /* capacity of the table */
};

static struct rnode *rnode_new(u32 mode)
{
    struct rnode *n = kzalloc(sizeof *n);
    if (!n) return NULL;
    n->ino = (u32)n >> 4;
    n->mode = mode;
    n->mtime = time_unix();
    return n;
}

static struct rnode *node_of(u32 ino) { return (struct rnode *)(ino << 4 | N2D_RAM_BASE); }

static void sync_inode(struct inode *ip)
{
    struct rnode *n = ip->priv;
    ip->mode = n->mode;
    ip->nlink = n->nlink;
    ip->size = n->size;
    ip->atime = ip->mtime = ip->ctime = n->mtime;
}

static void free_pages_from(struct rnode *n, u32 first)
{
    u32 i;
    for (i = first; i < n->npage; i++)
        if (n->page[i]) {
            page_free(n->page[i]);
            n->page[i] = NULL;
        }
}

static void rnode_free(struct rnode *n)
{
    free_pages_from(n, 0);
    kfree(n->page);
    kfree(n);
}

static int ram_load(struct inode *ip)
{
    ip->priv = node_of(ip->ino);
    ((struct rnode *)ip->priv)->opens = 1;
    sync_inode(ip);
    return 0;
}

static void ram_evict(struct inode *ip)
{
    struct rnode *n = ip->priv;
    n->opens = 0;
    if (n->nlink == 0) rnode_free(n);
}

static struct rdent **find(struct rnode *d, const char *name, u32 len)
{
    struct rdent **pp = &d->ents;
    while (*pp && !(str_len((*pp)->name) == len && !memcmp((*pp)->name, name, len))) pp = &(*pp)->next;
    return pp;
}

static int ram_lookup(struct inode *dir, const char *name, u32 len, u32 *ino)
{
    struct rdent *e = *find(dir->priv, name, len);
    if (!e) return -N2D_ENOENT;
    *ino = e->node->ino;
    return 0;
}

static int add_entry(struct rnode *d, const char *name, u32 len, struct rnode *n)
{
    struct rdent *e = kmalloc((u32)sizeof *e + len), **pp = &d->ents;
    if (!e) return -N2D_ENOSPC;
    memcpy(e->name, name, len);
    e->name[len] = 0;
    e->node = n;
    e->id = ++d->last_id;
    e->next = NULL;
    while (*pp) pp = &(*pp)->next;
    *pp = e;
    d->mtime = time_unix();
    return 0;
}

static int ram_is_dir(const struct rnode *n) { return (n->mode & N2D_S_IFMT) == N2D_S_IFDIR; }

static int ram_create(struct inode *dir, const char *name, u32 len, u32 mode, u32 *ino)
{
    struct rnode *d = dir->priv, *n = vm_available() ? rnode_new(mode) : NULL;
    int r;

    if (!n) return -N2D_ENOSPC;
    r = add_entry(d, name, len, n);
    if (r < 0) {
        kfree(n);
        return r;
    }
    n->nlink = ram_is_dir(n) ? 2 : 1;
    if (ram_is_dir(n)) d->nlink++;
    sync_inode(dir);
    *ino = n->ino;
    return 0;
}

static void remove_entry(struct rnode *d, struct rdent **pp)
{
    struct rdent *e = *pp;
    *pp = e->next;
    kfree(e);
    d->mtime = time_unix();
}

static void drop_link(struct rnode *d, struct inode *victim)
{
    struct rnode *n = victim->priv;
    if (ram_is_dir(n)) {
        n->nlink = 0;
        d->nlink--;
    } else {
        n->nlink--;
    }
    sync_inode(victim);
}

static int ram_unlink(struct inode *dir, const char *name, u32 len, struct inode *victim)
{
    struct rnode *d = dir->priv;
    remove_entry(d, find(d, name, len));
    drop_link(d, victim);
    sync_inode(dir);
    return 0;
}

static int ram_rename(struct inode *odir, const char *oname, u32 olen,
                      struct inode *ndir, const char *nname, u32 nlen,
                      struct inode *moved, struct inode *victim)
{
    struct rnode *od = odir->priv, *nd = ndir->priv, *n = moved->priv;
    int r;

    /* The only step that can fail comes first. */
    if (victim) {
        (*find(nd, nname, nlen))->node = n;
        nd->mtime = time_unix();
        drop_link(nd, victim);
    } else {
        /* The new name may be longer than the old one: memory, as in ram_create. */
        r = vm_available() ? add_entry(nd, nname, nlen, n) : -N2D_ENOSPC;
        if (r < 0) return r;
    }
    remove_entry(od, find(od, oname, olen));
    if (ram_is_dir(n)) {
        od->nlink--;
        nd->nlink++;
    }
    sync_inode(odir);
    sync_inode(ndir);
    return 0;
}

static int ram_readdir(struct inode *dir, u32 *cookie, struct vdirent *de)
{
    struct rdent *e = ((struct rnode *)dir->priv)->ents;
    while (e && e->id <= *cookie) e = e->next;
    if (!e) return 0;
    *cookie = e->id;
    de->ino = e->node->ino;
    de->mode = e->node->mode;
    str_copy(de->name, e->name, sizeof de->name);
    return 1;
}

static int ram_read(struct inode *ip, u32 off, void *buf, u32 n)
{
    struct rnode *f = ip->priv;
    u32 done = 0;

    if (off >= f->size) return 0;
    n = min_u32(n, f->size - off);
    while (done < n) {
        u32 i = (off + done) >> PAGE_SHIFT, po = (off + done) & PAGE_MASK;
        u32 c = min_u32(n - done, PAGE_SIZE - po);
        u8 *p = i < f->npage ? f->page[i] : NULL;
        if (p) memcpy((char *)buf + done, p + po, c);
        else memset((char *)buf + done, 0, c);
        done += c;
    }
    return (int)n;
}

static int grow_table(struct rnode *f, u32 need)
{
    u32 cap = f->npage ? f->npage : 4;
    u8 **t;
    if (need <= f->npage) return 0;
    while (cap < need) cap *= 2;
    /* Megabytes for a byte written far out: like the pages themselves, never
     * from memory that processes were promised. */
    t = vm_available() > cap * (u32)sizeof *t / PAGE_SIZE ? kzalloc(cap * (u32)sizeof *t) : NULL;
    if (!t) return -N2D_ENOSPC;
    if (f->npage) memcpy(t, f->page, f->npage * (u32)sizeof *t);
    kfree(f->page);
    f->page = t;
    f->npage = cap;
    return 0;
}

static int ram_write(struct inode *ip, u32 off, const void *buf, u32 n)
{
    struct rnode *f = ip->priv;
    u32 done = 0;
    int r = 0;

    while (done < n) {
        u32 i = (off + done) >> PAGE_SHIFT, po = (off + done) & PAGE_MASK;
        u32 c = min_u32(n - done, PAGE_SIZE - po);
        r = grow_table(f, i + 1);
        if (r < 0) break;
        if (!f->page[i]) {
            f->page[i] = vm_available() ? page_zalloc(0) : NULL;
            if (!f->page[i]) {
                r = -N2D_ENOSPC;
                break;
            }
        }
        memcpy(f->page[i] + po, (const char *)buf + done, c);
        done += c;
        if (off + done > f->size) f->size = off + done;
    }
    if (done) f->mtime = time_unix();
    sync_inode(ip);
    return done || !n ? (int)done : r;
}

static int ram_truncate(struct inode *ip, u32 size)
{
    struct rnode *f = ip->priv;
    if (size < f->size) {
        free_pages_from(f, PG_UP(size) >> PAGE_SHIFT);
        if ((size & PAGE_MASK) && (size >> PAGE_SHIFT) < f->npage && f->page[size >> PAGE_SHIFT])
            memset(f->page[size >> PAGE_SHIFT] + (size & PAGE_MASK), 0, PAGE_SIZE - (size & PAGE_MASK));
    }
    f->size = size;
    f->mtime = time_unix();
    sync_inode(ip);
    return 0;
}

static int ram_link(struct inode *dir, const char *name, u32 len, struct inode *target)
{
    struct rnode *n = target->priv;
    /* A name is memory, as in ram_create. */
    int r = vm_available() ? add_entry(dir->priv, name, len, n) : -N2D_ENOSPC;
    if (r < 0) return r;
    n->nlink++;
    sync_inode(target);
    sync_inode(dir);
    return 0;
}

/* There is one time here: the modification time. */
static int ram_setattr(struct inode *ip, u32 mask, u32 mode, s64 atime, s64 mtime)
{
    struct rnode *n = ip->priv;
    (void)atime;
    if (mask & ATTR_MODE) n->mode = (n->mode & N2D_S_IFMT) | mode;
    if (mask & ATTR_MTIME) n->mtime = mtime;
    sync_inode(ip);
    return 0;
}

static int ram_statfs(struct super *sb, struct n2d_statfs *out)
{
    (void)sb;
    out->f_blocks = page_total_count();
    out->f_bfree = vm_available();
    return 0;
}

static const struct fsops ram_ops = {
    .name = "ramfs", .load = ram_load, .evict = ram_evict, .lookup = ram_lookup, .create = ram_create,
    .unlink = ram_unlink, .rename = ram_rename, .readdir = ram_readdir, .read = ram_read,
    .write = ram_write, .truncate = ram_truncate, .link = ram_link, .setattr = ram_setattr,
    .statfs = ram_statfs
};

struct super *ramfs_create(void)
{
    struct super *sb = kzalloc(sizeof *sb);
    struct rnode *n = rnode_new(N2D_S_IFDIR | 0755);
    if (!sb || !n) panic("ramfs: no memory");
    n->nlink = 2;
    sb->ops = &ram_ops;
    sb->root_ino = n->ino;
    return sb;
}
