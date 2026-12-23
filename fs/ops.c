/* n2fs: the public operations. Every one follows the same pattern: look things
 * up and check (errors leave no trace), n2_begin, then change; a failure while
 * changing poisons the instance (n2_fail), so nothing partial is ever committed. */
#include "n2fs_int.h"

static void lock(struct n2fs *fs)
{
    if (fs->port.lock)
        fs->port.lock(fs->port.ctx);
}

static void unlock(struct n2fs *fs)
{
    if (fs->port.unlock)
        fs->port.unlock(fs->port.ctx);
}

static int64_t now(struct n2fs *fs)
{
    return fs->port.now(fs->port.ctx);
}

/* ---- names ---- */

static int is_dot(const char *s, size_t n)
{
    return n == 1 && s[0] == '.';
}

static int is_dotdot(const char *s, size_t n)
{
    return n == 2 && s[0] == '.' && s[1] == '.';
}

static int check_name(const char *s, size_t n)
{
    size_t i;
    if (n > N2FS_NAME_MAX)
        return -N2D_ENAMETOOLONG;
    if (n == 0)
        return -N2D_EINVAL;
    for (i = 0; i < n; i++)
        if (s[i] == '/' || s[i] == 0)
            return -N2D_EINVAL;
    return 0;
}

static int get_dir(struct n2fs *fs, uint32_t ino, const char *name, size_t len, struct inode *in)
{
    int r = check_name(name, len);
    if (r)
        return r;
    r = n2_iget(fs, ino, in);
    if (r)
        return r;
    return is_dir(in) ? 0 : -N2D_ENOTDIR;
}

/* ---- held and orphan inodes ---- */

static struct held **held_find(struct n2fs *fs, uint32_t ino)
{
    struct held **pp = &fs->held[ino % HELD_BUCKETS];
    while (*pp && (*pp)->ino != ino)
        pp = &(*pp)->next;
    return pp;
}

static int orphan_set(struct n2fs *fs, uint32_t from, uint32_t to)
{
    struct buf *b;
    uint32_t i;
    int r = n2_get(fs, fs->g.orphan, GET_READ, &b);
    if (r)
        return r;
    r = -N2D_EIO;
    for (i = 1; i <= ORPHAN_SLOTS; i++)
        if (get32(b->data + 4 * i) == from) {
            put32(b->data + 4 * i, to);
            r = n2_dirty_meta(fs, b);
            break;
        }
    n2_put(fs, b);
    return r;
}

/* Free an inode listed in the orphan block. Inside a transaction. */
int n2_orphan_drop(struct n2fs *fs, uint32_t ino)
{
    struct inode in;
    int r = n2_iget(fs, ino, &in);
    if (r)
        return r;
    if (in.nlink)
        return -N2D_EIO;
    r = orphan_set(fs, ino, 0);
    if (r)
        return r;
    if (fs->norphans)
        fs->norphans--;
    return n2_ifree(fs, &in);
}

static int must_orphan(struct n2fs *fs, uint32_t ino)
{
    return *held_find(fs, ino) != 0;
}

/* The last name of `in` is gone (nlink is already 0). */
static int drop_inode(struct n2fs *fs, struct inode *in)
{
    int r;
    if (!must_orphan(fs, in->ino))
        return n2_ifree(fs, in);
    r = orphan_set(fs, 0, in->ino);
    if (r)
        return r;
    fs->norphans++;
    return n2_iput(fs, in);
}

static int do_hold(struct n2fs *fs, uint32_t ino)
{
    struct held **pp = held_find(fs, ino), *h;
    struct inode in;
    int r;
    if (*pp) {
        (*pp)->refs++;
        return 0;
    }
    r = n2_iget(fs, ino, &in);
    if (!r && in.nlink == 0)
        r = -N2D_EIO;              /* unlinked inodes are freed, unless they were held already */
    if (r)
        return r;
    h = fs->port.alloc(fs->port.ctx, sizeof *h);
    if (!h)
        return -N2D_ENOMEM;
    h->ino = ino;
    h->refs = 1;
    h->next = 0;
    *pp = h;
    return 0;
}

static int do_release(struct n2fs *fs, uint32_t ino)
{
    struct held **pp = held_find(fs, ino), *h = *pp;
    struct inode in;
    int r;
    if (!h)
        return -N2D_EINVAL;
    if (--h->refs)
        return 0;
    *pp = h->next;
    fs->port.free(fs->port.ctx, h);
    if (fs->ro)
        return 0;
    r = n2_iget(fs, ino, &in);
    if (r)
        return r;
    if (in.nlink)
        return 0;
    r = n2_begin(fs, 0);
    if (r)
        return r;
    return n2_orphan_drop(fs, ino) ? n2_fail(fs) : 0;
}

/* ---- lookup and readdir ---- */

static int do_lookup(struct n2fs *fs, uint32_t dir, const char *name, size_t len, uint32_t *ino)
{
    struct inode d;
    struct dirloc loc;
    int r = get_dir(fs, dir, name, len, &d);
    if (r)
        return r;
    if (is_dot(name, len)) {
        *ino = dir;
        return 0;
    }
    if (is_dotdot(name, len)) {
        if (d.nlink == 0)
            return -N2D_ENOENT;
        *ino = d.parent;
        return 0;
    }
    r = n2_dir_find(fs, &d, (const uint8_t *)name, (uint32_t)len, &loc);
    if (r)
        return r;
    if (!loc.ino)
        return -N2D_ENOENT;
    *ino = loc.ino;
    return 0;
}

static int do_readdir(struct n2fs *fs, uint32_t dir, uint32_t *cookie, struct n2fs_dirent *out)
{
    struct inode d;
    int r = n2_iget(fs, dir, &d);
    if (r)
        return r;
    if (!is_dir(&d))
        return -N2D_ENOTDIR;
    return n2_dir_next(fs, &d, cookie, out);
}

/* ---- creating names ---- */

/* Checks shared by everything that adds a new name. */
static int prepare_add(struct n2fs *fs, uint32_t dir, const char *name, size_t len,
                       struct inode *d, struct dirloc *loc, uint32_t *need)
{
    int r = get_dir(fs, dir, name, len, d);
    if (r)
        return r;
    if (is_dot(name, len) || is_dotdot(name, len))
        return -N2D_EEXIST;
    if (d->nlink == 0)
        return -N2D_ENOENT;
    r = n2_dir_find(fs, d, (const uint8_t *)name, (uint32_t)len, loc);
    if (r)
        return r;
    if (loc->ino)
        return -N2D_EEXIST;
    return n2_dir_need(fs, d, loc, need);
}

struct newnode {
    uint32_t mode, uid, gid, rdev;
    const uint8_t *target;         /* symlinks */
    uint32_t target_len;
};

static int new_node(struct n2fs *fs, struct inode *d, const char *name, size_t len,
                    const struct dirloc *loc, const struct newnode *nn, uint32_t *ino)
{
    struct inode in;
    struct buf *b;
    uint8_t raw[INLINE_LINK];
    uint32_t p;
    int r, fresh;

    r = n2_ialloc(fs, &in);
    if (r)
        return r;
    in.mode = nn->mode;
    in.uid = nn->uid;
    in.gid = nn->gid;
    in.nlink = 1;
    in.atime = in.mtime = in.ctime = now(fs);
    if (is_dir(&in)) {
        in.nlink = 2;
        in.parent = d->ino;
        d->nlink++;
    } else if (is_lnk(&in)) {
        in.size = nn->target_len;
        if (nn->target_len <= INLINE_LINK) {
            memset(raw, 0, sizeof raw);
            memcpy(raw, nn->target, nn->target_len);
            n2_link_set(&in, raw);
        } else {
            r = n2_bmap_alloc(fs, &in, 0, &p, &fresh);
            if (r)
                return r;
            r = n2_get(fs, p, GET_ZERO, &b);
            if (r)
                return r;
            memcpy(b->data, nn->target, nn->target_len);
            r = n2_dirty_meta(fs, b);
            n2_put(fs, b);
            if (r)
                return r;
        }
    } else if (!is_reg(&in)) {
        in.parent = nn->rdev;
    }
    r = n2_iput(fs, &in);
    if (r)
        return r;
    r = n2_dir_insert(fs, d, (const uint8_t *)name, (uint32_t)len, in.ino, in.mode >> 12, loc);
    if (r)
        return r;
    d->mtime = d->ctime = in.ctime;
    *ino = in.ino;
    return n2_iput(fs, d);
}

static int add_node(struct n2fs *fs, uint32_t dir, const char *name, size_t len,
                    const struct newnode *nn, uint32_t *ino)
{
    struct inode d;
    struct dirloc loc;
    uint32_t need = 0;
    int r = prepare_add(fs, dir, name, len, &d, &loc, &need);

    if (r)
        return r;
    if ((nn->mode & N2D_S_IFMT) == N2D_S_IFDIR && d.nlink >= N2FS_LINK_MAX)
        return -N2D_EMLINK;
    if (nn->target_len > INLINE_LINK)
        need++;
    if (!fs->ro && fs->free_inodes == 0)
        return -N2D_ENOSPC;
    r = n2_begin(fs, need);
    if (r)
        return r;
    return new_node(fs, &d, name, len, &loc, nn, ino) ? n2_fail(fs) : 0;
}

static int do_link(struct n2fs *fs, uint32_t ino, uint32_t dir, const char *name, size_t len)
{
    struct inode d, in;
    struct dirloc loc;
    uint32_t need;
    int r = n2_iget(fs, ino, &in);

    if (r)
        return r;
    if (is_dir(&in))
        return -N2D_EPERM;
    r = prepare_add(fs, dir, name, len, &d, &loc, &need);
    if (r)
        return r;
    if (in.nlink == 0)
        return -N2D_ENOENT;
    if (in.nlink >= N2FS_LINK_MAX)
        return -N2D_EMLINK;
    r = n2_begin(fs, need);
    if (r)
        return r;
    in.nlink++;
    in.ctime = d.mtime = d.ctime = now(fs);
    r = n2_dir_insert(fs, &d, (const uint8_t *)name, (uint32_t)len, ino, in.mode >> 12, &loc);
    if (!r)
        r = n2_iput(fs, &in);
    if (!r)
        r = n2_iput(fs, &d);
    return r ? n2_fail(fs) : 0;
}

/* ---- removing names ---- */

static int do_remove(struct n2fs *fs, uint32_t dir, const char *name, size_t len, int want_dir)
{
    struct inode d, in;
    struct dirloc loc;
    int r = get_dir(fs, dir, name, len, &d);

    if (r)
        return r;
    if (is_dot(name, len))
        return want_dir ? -N2D_EINVAL : -N2D_EISDIR;
    if (is_dotdot(name, len))
        return want_dir ? -N2D_ENOTEMPTY : -N2D_EISDIR;
    r = n2_dir_find(fs, &d, (const uint8_t *)name, (uint32_t)len, &loc);
    if (r)
        return r;
    if (!loc.ino)
        return -N2D_ENOENT;
    r = n2_iget(fs, loc.ino, &in);
    if (r)
        return r == -N2D_ENOENT ? -N2D_EIO : r;
    if (want_dir) {
        if (!is_dir(&in))
            return -N2D_ENOTDIR;
        if (in.ino == N2FS_ROOT_INO)
            return -N2D_EBUSY;
        if (in.size)
            return -N2D_ENOTEMPTY;
    } else if (is_dir(&in)) {
        return -N2D_EISDIR;
    }
    if ((want_dir || in.nlink == 1) && must_orphan(fs, in.ino) && fs->norphans >= ORPHAN_SLOTS)
        return -N2D_ENFILE;
    if (in.nlink == 0 || (want_dir && d.nlink < 3))
        return -N2D_EIO;
    r = n2_begin(fs, 0);
    if (r)
        return r;
    d.mtime = d.ctime = in.ctime = now(fs);
    if (want_dir) {
        in.nlink = 0;
        d.nlink--;
    } else {
        in.nlink--;
    }
    r = n2_dir_remove(fs, &d, &loc);
    if (!r)
        r = n2_iput(fs, &d);
    if (!r)
        r = in.nlink ? n2_iput(fs, &in) : drop_inode(fs, &in);
    return r ? n2_fail(fs) : 0;
}

/* Is `ino` the directory `d` or one of its ancestors? 1, 0 or -errno. */
static int is_above(struct n2fs *fs, uint32_t ino, const struct inode *d)
{
    struct inode cur = *d;
    uint32_t steps = 0;
    int r;
    while (cur.ino != ino) {
        if (cur.ino == N2FS_ROOT_INO)
            return 0;
        if (++steps > fs->g.inodes)
            return -N2D_EIO;
        r = n2_iget(fs, cur.parent, &cur);
        if (r || !is_dir(&cur))
            return -N2D_EIO;
    }
    return 1;
}

static int do_rename(struct n2fs *fs, uint32_t odir, const char *oname, size_t olen,
                     uint32_t ndir, const char *nname, size_t nlen)
{
    struct inode od, nd_store, *nd, src, tgt;
    struct dirloc ol, nl;
    uint32_t need = 0;
    int r, dir, moved;

    r = get_dir(fs, odir, oname, olen, &od);
    if (r)
        return r;
    r = get_dir(fs, ndir, nname, nlen, &nd_store);
    if (r)
        return r;
    nd = odir == ndir ? &od : &nd_store;
    if (is_dot(oname, olen) || is_dotdot(oname, olen) || is_dot(nname, nlen) || is_dotdot(nname, nlen))
        return -N2D_EINVAL;
    r = n2_dir_find(fs, &od, (const uint8_t *)oname, (uint32_t)olen, &ol);
    if (r)
        return r;
    if (!ol.ino || nd->nlink == 0)
        return -N2D_ENOENT;
    r = n2_iget(fs, ol.ino, &src);
    if (r)
        return r == -N2D_ENOENT ? -N2D_EIO : r;
    dir = is_dir(&src);
    moved = dir && nd != &od;
    if (src.ino == odir)
        return -N2D_EIO;
    if (moved) {
        r = is_above(fs, src.ino, nd);
        if (r)
            return r < 0 ? r : -N2D_EINVAL;
    }
    r = n2_dir_find(fs, nd, (const uint8_t *)nname, (uint32_t)nlen, &nl);
    if (r)
        return r;
    if (nl.ino == src.ino)
        return 0;
    if (nl.ino) {
        r = n2_iget(fs, nl.ino, &tgt);
        if (r)
            return r == -N2D_ENOENT ? -N2D_EIO : r;
        if (dir && !is_dir(&tgt))
            return -N2D_ENOTDIR;
        if (!dir && is_dir(&tgt))
            return -N2D_EISDIR;
        if (dir && tgt.size)
            return -N2D_ENOTEMPTY;
        if (tgt.nlink == 0 || tgt.ino == odir || tgt.ino == ndir || tgt.ino == N2FS_ROOT_INO)
            return -N2D_EIO;
        if ((dir || tgt.nlink == 1) && must_orphan(fs, tgt.ino) && fs->norphans >= ORPHAN_SLOTS)
            return -N2D_ENFILE;
    } else {
        if (moved && nd->nlink >= N2FS_LINK_MAX)
            return -N2D_EMLINK;
        r = n2_dir_need(fs, nd, &nl, &need);
        if (r)
            return r;
    }
    if (dir && od.nlink < 3)
        return -N2D_EIO;
    r = n2_begin(fs, need);
    if (r)
        return r;

    src.ctime = od.mtime = od.ctime = nd->mtime = nd->ctime = now(fs);
    if (nl.ino) {
        r = n2_dir_replace(fs, nd, &nl, src.ino, src.mode >> 12);
        if (r)
            return n2_fail(fs);
        tgt.ctime = src.ctime;
        if (dir) {
            tgt.nlink = 0;
            nd->nlink--;
        } else {
            tgt.nlink--;
        }
        r = tgt.nlink ? n2_iput(fs, &tgt) : drop_inode(fs, &tgt);
    } else {
        r = n2_dir_insert(fs, nd, (const uint8_t *)nname, (uint32_t)nlen, src.ino, src.mode >> 12, &nl);
    }
    if (!r)
        r = n2_dir_remove(fs, &od, &ol);
    if (moved) {
        od.nlink--;
        nd->nlink++;
        src.parent = nd->ino;
    }
    if (!r)
        r = n2_iput(fs, &src);
    if (!r)
        r = n2_iput(fs, &od);
    if (!r && nd != &od)
        r = n2_iput(fs, nd);
    return r ? n2_fail(fs) : 0;
}

/* ---- inode operations ---- */

static int32_t do_readlink(struct n2fs *fs, uint32_t ino, char *buf, uint32_t size)
{
    struct inode in;
    struct buf *b;
    uint8_t raw[INLINE_LINK];
    uint32_t p;
    int r = n2_iget(fs, ino, &in);

    if (r)
        return r;
    if (!is_lnk(&in))
        return -N2D_EINVAL;
    if (size > in.size)
        size = (uint32_t)in.size;
    if (in.size <= INLINE_LINK) {
        n2_link_get(&in, raw);
        memcpy(buf, raw, size);
        return (int32_t)size;
    }
    r = n2_bmap(fs, &in, 0, &p);
    if (r)
        return r;
    if (!p)
        return -N2D_EIO;
    r = n2_get(fs, p, GET_READ, &b);
    if (r)
        return r;
    memcpy(buf, b->data, size);
    n2_put(fs, b);
    return (int32_t)size;
}

static int do_getattr(struct n2fs *fs, uint32_t ino, struct n2fs_attr *a)
{
    struct inode in;
    int r = n2_iget(fs, ino, &in);
    if (r)
        return r;
    a->ino = ino;
    a->mode = in.mode;
    a->nlink = in.nlink;
    a->uid = in.uid;
    a->gid = in.gid;
    a->rdev = is_dir(&in) || is_reg(&in) || is_lnk(&in) ? 0 : in.parent;
    a->blocks = in.blocks;
    a->generation = in.gen;
    a->size = in.size;
    a->atime = in.atime;
    a->mtime = in.mtime;
    a->ctime = in.ctime;
    return 0;
}

static int do_setattr(struct n2fs *fs, uint32_t ino, const struct n2fs_attr *a, uint32_t mask)
{
    struct inode in;
    int r = n2_iget(fs, ino, &in);
    if (r)
        return r;
    r = n2_begin(fs, 0);
    if (r)
        return r;
    if (mask & N2FS_SET_MODE)
        in.mode = (in.mode & N2D_S_IFMT) | (a->mode & 07777);
    if (mask & N2FS_SET_UID)
        in.uid = a->uid;
    if (mask & N2FS_SET_GID)
        in.gid = a->gid;
    if (mask & N2FS_SET_ATIME)
        in.atime = a->atime;
    if (mask & N2FS_SET_MTIME)
        in.mtime = a->mtime;
    in.ctime = now(fs);
    return n2_iput(fs, &in) ? n2_fail(fs) : 0;
}

/* ---- API ---- */

int n2fs_sync(struct n2fs *fs)
{
    int r;
    lock(fs);
    r = fs->ro ? 0 : n2_commit(fs);
    unlock(fs);
    return r;
}

int n2fs_fsync(struct n2fs *fs, uint32_t ino)
{
    (void)ino;                     /* the transaction is shared: commit it all */
    return n2fs_sync(fs);
}

int n2fs_statfs(struct n2fs *fs, struct n2fs_statfs *out)
{
    lock(fs);
    out->block_size = BSIZE;
    out->total_blocks = fs->g.total - 1 - fs->g.data_start;
    out->free_blocks = fs->free_blocks;
    out->total_inodes = fs->g.inodes - 1;
    out->free_inodes = fs->free_inodes;
    out->name_max = N2FS_NAME_MAX;
    unlock(fs);
    return 0;
}

int n2fs_lookup(struct n2fs *fs, uint32_t dir, const char *name, size_t len, uint32_t *ino)
{
    int r;
    lock(fs);
    r = do_lookup(fs, dir, name, len, ino);
    unlock(fs);
    return r;
}

int n2fs_create(struct n2fs *fs, uint32_t dir, const char *name, size_t len, uint32_t mode,
                uint32_t uid, uint32_t gid, uint32_t rdev, uint32_t *ino)
{
    struct newnode nn;
    uint32_t type = mode & N2D_S_IFMT;
    int r;
    if (type == 0)
        type = N2D_S_IFREG;
    if (type != N2D_S_IFREG && type != N2D_S_IFCHR && type != N2D_S_IFBLK && type != N2D_S_IFIFO &&
        type != N2D_S_IFSOCK)
        return -N2D_EINVAL;
    memset(&nn, 0, sizeof nn);
    nn.mode = type | (mode & 07777);
    nn.uid = uid;
    nn.gid = gid;
    nn.rdev = rdev;
    lock(fs);
    r = add_node(fs, dir, name, len, &nn, ino);
    unlock(fs);
    return r;
}

int n2fs_mkdir(struct n2fs *fs, uint32_t dir, const char *name, size_t len, uint32_t mode,
               uint32_t uid, uint32_t gid, uint32_t *ino)
{
    struct newnode nn;
    int r;
    memset(&nn, 0, sizeof nn);
    nn.mode = N2D_S_IFDIR | (mode & 07777);
    nn.uid = uid;
    nn.gid = gid;
    lock(fs);
    r = add_node(fs, dir, name, len, &nn, ino);
    unlock(fs);
    return r;
}

int n2fs_symlink(struct n2fs *fs, uint32_t dir, const char *name, size_t len,
                 const char *target, size_t target_len, uint32_t uid, uint32_t gid, uint32_t *ino)
{
    struct newnode nn;
    int r;
    if (target_len == 0)
        return -N2D_ENOENT;
    if (target_len > N2FS_SYMLINK_MAX)
        return -N2D_ENAMETOOLONG;
    memset(&nn, 0, sizeof nn);
    nn.mode = N2D_S_IFLNK | 0777;
    nn.uid = uid;
    nn.gid = gid;
    nn.target = (const uint8_t *)target;
    nn.target_len = (uint32_t)target_len;
    lock(fs);
    r = add_node(fs, dir, name, len, &nn, ino);
    unlock(fs);
    return r;
}

int n2fs_link(struct n2fs *fs, uint32_t ino, uint32_t dir, const char *name, size_t len)
{
    int r;
    lock(fs);
    r = do_link(fs, ino, dir, name, len);
    unlock(fs);
    return r;
}

int n2fs_unlink(struct n2fs *fs, uint32_t dir, const char *name, size_t len)
{
    int r;
    lock(fs);
    r = do_remove(fs, dir, name, len, 0);
    unlock(fs);
    return r;
}

int n2fs_rmdir(struct n2fs *fs, uint32_t dir, const char *name, size_t len)
{
    int r;
    lock(fs);
    r = do_remove(fs, dir, name, len, 1);
    unlock(fs);
    return r;
}

int n2fs_rename(struct n2fs *fs, uint32_t odir, const char *oname, size_t olen,
                uint32_t ndir, const char *nname, size_t nlen)
{
    int r;
    lock(fs);
    r = do_rename(fs, odir, oname, olen, ndir, nname, nlen);
    unlock(fs);
    return r;
}

int n2fs_readdir(struct n2fs *fs, uint32_t dir, uint32_t *cookie, struct n2fs_dirent *out)
{
    int r;
    lock(fs);
    r = do_readdir(fs, dir, cookie, out);
    unlock(fs);
    return r;
}

int32_t n2fs_read(struct n2fs *fs, uint32_t ino, uint64_t off, void *buf, uint32_t count)
{
    int32_t r;
    lock(fs);
    r = n2_file_read(fs, ino, off, buf, count);
    unlock(fs);
    return r;
}

int32_t n2fs_write(struct n2fs *fs, uint32_t ino, uint64_t off, const void *buf, uint32_t count)
{
    int32_t r;
    lock(fs);
    r = n2_file_write(fs, ino, off, buf, count);
    unlock(fs);
    return r;
}

int n2fs_truncate(struct n2fs *fs, uint32_t ino, uint64_t size)
{
    int r;
    lock(fs);
    r = n2_file_truncate(fs, ino, size);
    unlock(fs);
    return r;
}

int32_t n2fs_readlink(struct n2fs *fs, uint32_t ino, char *buf, uint32_t size)
{
    int32_t r;
    lock(fs);
    r = do_readlink(fs, ino, buf, size);
    unlock(fs);
    return r;
}

int n2fs_getattr(struct n2fs *fs, uint32_t ino, struct n2fs_attr *out)
{
    int r;
    lock(fs);
    r = do_getattr(fs, ino, out);
    unlock(fs);
    return r;
}

int n2fs_setattr(struct n2fs *fs, uint32_t ino, const struct n2fs_attr *in, uint32_t mask)
{
    int r;
    lock(fs);
    r = do_setattr(fs, ino, in, mask);
    unlock(fs);
    return r;
}

int n2fs_hold(struct n2fs *fs, uint32_t ino)
{
    int r;
    lock(fs);
    r = do_hold(fs, ino);
    unlock(fs);
    return r;
}

int n2fs_release(struct n2fs *fs, uint32_t ino)
{
    int r;
    lock(fs);
    r = do_release(fs, ino);
    unlock(fs);
    return r;
}
