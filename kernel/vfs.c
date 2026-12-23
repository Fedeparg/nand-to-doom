/* Inode cache, mounts, path resolution, and operations on inodes. No function
 * here sleeps, and file systems must not either: with a non-preemptible kernel
 * every operation is atomic. */
#include "blk.h"
#include "vfs.h"
#include "proc.h"
#include "vm.h"

#define NHASH 64
static struct inode *hash[NHASH];
static struct inode *root;
static struct super *supers[8];
static u32 nsupers;

static u32 hash_of(struct super *sb, u32 ino) { return (ino ^ (sb->dev << 4)) % NHASH; }

struct inode *inode_ref(struct inode *ip)
{
    ip->ref++;
    return ip;
}

int inode_get(struct super *sb, u32 ino, struct inode **out)
{
    struct inode **h = &hash[hash_of(sb, ino)], *ip;
    int r;

    for (ip = *h; ip; ip = ip->hnext)
        if (ip->sb == sb && ip->ino == ino) {
            *out = inode_ref(ip);
            return 0;
        }
    ip = kzalloc(sizeof *ip);
    if (!ip) return -N2D_ENOMEM;
    ip->sb = sb;
    ip->ino = ino;
    ip->ref = 1;
    r = sb->ops->load(ip);
    if (r < 0) {
        kfree(ip);
        return r;
    }
    ip->hnext = *h;
    *h = ip;
    *out = ip;
    return 0;
}

void inode_put(struct inode *ip)
{
    while (ip) {
        struct inode **h, *parent;
        KASSERT(ip->ref > 0);
        if (--ip->ref) return;
        h = &hash[hash_of(ip->sb, ip->ino)];
        while (*h != ip) h = &(*h)->hnext;
        *h = ip->hnext;
        if (ip->sb->ops->evict) ip->sb->ops->evict(ip);
        parent = ip->parent;
        kfree(ip->name);
        kfree(ip);
        ip = parent;            /* drop the reference the child held */
    }
}

static int is_dir(const struct inode *ip) { return (ip->mode & N2D_S_IFMT) == N2D_S_IFDIR; }
static int is_reg(const struct inode *ip) { return (ip->mode & N2D_S_IFMT) == N2D_S_IFREG; }
static int is_dev(const struct inode *ip)
{
    u32 t = ip->mode & N2D_S_IFMT;
    return t == N2D_S_IFCHR || t == N2D_S_IFBLK;
}

struct inode *vfs_root(void) { return root ? inode_ref(root) : NULL; }

/* Remember where a directory was found, so ".." and getcwd need no help from
 * the file system. A damaged one may show a directory below itself: refused,
 * because walks up the parents must end. */
static int dir_attach(struct inode *ip, struct inode *dir, const char *name, u32 len)
{
    char *n;
    struct inode *a;
    if (ip->parent == dir && str_len(ip->name) == len && !memcmp(ip->name, name, len)) return 0;
    if (ip->parent != dir)
        for (a = dir; a; a = a->parent)
            if (a == ip) return -N2D_EIO;
    n = kmalloc(len + 1);
    if (!n) return -N2D_ENOMEM;
    memcpy(n, name, len);
    n[len] = 0;
    kfree(ip->name);
    ip->name = n;
    inode_ref(dir);
    if (ip->parent) inode_put(ip->parent);
    ip->parent = dir;
    return 0;
}

/* One step down; returns a new reference with mounts followed. */
static int lookup_child(struct inode *dir, const char *name, u32 len, struct inode **out)
{
    u32 ino;
    struct inode *ip;
    int r;

    if (!is_dir(dir)) return -N2D_ENOTDIR;
    if (len > NAME_MAX_) return -N2D_ENAMETOOLONG;
    if (len == 1 && name[0] == '.') {
        *out = inode_ref(dir);
        return 0;
    }
    if (len == 2 && name[0] == '.' && name[1] == '.') {
        *out = inode_ref(dir->parent ? dir->parent : dir);
        return 0;
    }
    r = dir->sb->ops->lookup(dir, name, len, &ino);
    if (r < 0) return r;
    r = inode_get(dir->sb, ino, &ip);
    if (r < 0) return r;
    if (ip->mounted) {
        struct inode *m = inode_ref(ip->mounted);
        inode_put(ip);
        *out = m;
        return 0;
    }
    if (is_dir(ip)) {
        r = dir_attach(ip, dir, name, len);
        if (r < 0) {
            inode_put(ip);
            return r;
        }
    }
    *out = ip;
    return 0;
}

/* Resolve all but the last component if "last" is given, else everything.
 * The last component is returned as a pointer into path plus a length; it may
 * be "." or "..", and is empty only for "/" itself. */
static int walk_path(struct inode *base, const char *path, struct inode **out,
                     const char **last, u32 *lastlen, int *want_dir)
{
    struct inode *at;
    int r;

    if (!*path) return -N2D_ENOENT;
    at = inode_ref(*path == '/' ? root : base);
    if (want_dir) *want_dir = 0;
    if (last) {
        *last = path;
        *lastlen = 0;
    }
    for (;;) {
        const char *name, *rest;
        u32 len = 0;
        struct inode *next;

        while (*path == '/') path++;
        if (!*path) break;
        name = path;
        while (*path && *path != '/') {
            path++;
            len++;
        }
        rest = path;
        while (*rest == '/') rest++;
        if (last && !*rest) {
            *last = name;
            *lastlen = len;
            if (want_dir) *want_dir = *path == '/';
            if (!is_dir(at)) {
                inode_put(at);
                return -N2D_ENOTDIR;
            }
            break;
        }
        r = lookup_child(at, name, len, &next);
        inode_put(at);
        if (r < 0) return r;
        at = next;
        if (*path == '/' && !is_dir(at)) {
            inode_put(at);
            return -N2D_ENOTDIR;
        }
    }
    *out = at;
    return 0;
}

int path_lookup(struct inode *base, const char *path, struct inode **out)
{
    return walk_path(base, path, out, NULL, NULL, NULL);
}

static int is_dots(const char *n, u32 len)
{
    return n[0] == '.' && (len == 1 || (len == 2 && n[1] == '.'));
}

int vfs_mount(const char *path, struct super *sb)
{
    struct inode *at = NULL, *ip;
    int r;

    if (nsupers == ARRAY_LEN(supers)) return -N2D_ENOMEM;
    if (root) {
        r = path_lookup(root, path, &at);
        if (r < 0) return r;
        if (!is_dir(at)) r = -N2D_ENOTDIR;
        else if (at->sb->root == at) r = -N2D_EBUSY;    /* "/" or already a mount point */
        if (r < 0) {
            inode_put(at);
            return r;
        }
    }
    sb->dev = nsupers + 1;
    r = inode_get(sb, sb->root_ino, &ip);
    if (r < 0) {
        if (at) inode_put(at);
        return r;
    }
    sb->root = ip;
    supers[nsupers++] = sb;
    if (!at) {
        root = ip;
        return 0;
    }
    /* The mounted root takes the place of the covered directory, which stays
     * referenced for ever (there is no umount). */
    at->mounted = ip;
    return dir_attach(ip, at->parent, at->name, str_len(at->name));
}

/* Boot only: take back the first mount, before anything uses it. */
void vfs_unmount_root(void)
{
    KASSERT(nsupers == 1 && root->ref == 1);
    supers[0]->root = NULL;
    inode_put(root);
    root = NULL;
    nsupers = 0;
}

void vfs_sync(void)
{
    u32 i;
    for (i = 0; i < nsupers; i++)
        if (supers[i]->ops->sync) supers[i]->ops->sync(supers[i], NULL);
}

int vfs_read(struct inode *ip, u32 off, void *buf, u32 n)
{
    u32 done = 0;
    while (done < n) {
        int r = ip->sb->ops->read(ip, off + done, (char *)buf + done, n - done);
        if (r < 0) return r;
        if (r == 0) break;
        done += (u32)r;
    }
    return (int)done;
}

/* ---- name operations ---- */

static int make_node(struct inode *base, const char *path, u32 mode, int excl, struct inode **out)
{
    struct inode *dir, *ip;
    const char *name;
    u32 len, ino;
    int r, want_dir;

    r = walk_path(base, path, &dir, &name, &len, &want_dir);
    if (r < 0) return r;
    if (len == 0) r = excl ? -N2D_EEXIST : -N2D_EISDIR;
    else r = lookup_child(dir, name, len, &ip);
    if (r == 0) {
        if (excl) {
            inode_put(ip);
            r = -N2D_EEXIST;
        } else if (want_dir && !is_dir(ip)) {
            inode_put(ip);
            r = -N2D_ENOTDIR;
        } else {
            *out = ip;
        }
    } else if (r == -N2D_ENOENT && !(len == 0)) {
        if (want_dir && (mode & N2D_S_IFMT) != N2D_S_IFDIR) r = -N2D_EISDIR;
        else if (dir->sb->readonly) r = -N2D_EROFS;
        else if (dir->nlink == 0) r = -N2D_ENOENT;      /* removed while in use */
        else if (!dir->sb->ops->create) r = -N2D_EPERM;
        else {
            r = dir->sb->ops->create(dir, name, len, mode, &ino);
            if (r == 0) r = inode_get(dir->sb, ino, out);
            if (r == 0 && is_dir(*out)) {
                r = dir_attach(*out, dir, name, len);
                if (r < 0) inode_put(*out);
            }
        }
    }
    inode_put(dir);
    return r;
}

int vfs_create_path(const char *path, u32 mode, struct inode **out)
{
    return make_node(root, path, mode, 1, out);
}

static int dir_empty(struct inode *dir)
{
    struct vdirent *de = kmalloc(sizeof *de);
    u32 cookie = 0;
    int r;
    if (!de) return -N2D_ENOMEM;
    r = dir->sb->ops->readdir(dir, &cookie, de);
    kfree(de);
    if (r < 0) return r;
    return r == 0 ? 0 : -N2D_ENOTEMPTY;
}

static int do_unlink(struct inode *base, const char *path, int rmdir)
{
    struct inode *dir, *ip;
    const char *name;
    u32 len;
    int r, want_dir;

    r = walk_path(base, path, &dir, &name, &len, &want_dir);
    if (r < 0) return r;
    if (len == 0) r = -N2D_EBUSY;
    else if (is_dots(name, len)) r = rmdir ? (len == 1 ? -N2D_EINVAL : -N2D_ENOTEMPTY) : -N2D_EISDIR;
    else r = lookup_child(dir, name, len, &ip);
    if (r == 0) {
        if (ip->sb != dir->sb) r = -N2D_EBUSY;
        else if (rmdir && !is_dir(ip)) r = -N2D_ENOTDIR;
        else if (!rmdir && is_dir(ip)) r = -N2D_EISDIR;
        else if (want_dir && !is_dir(ip)) r = -N2D_ENOTDIR;
        else if (dir->sb->readonly) r = -N2D_EROFS;
        else if (!dir->sb->ops->unlink) r = -N2D_EPERM;
        else if (rmdir) r = dir_empty(ip);
        if (r == 0) r = dir->sb->ops->unlink(dir, name, len, ip);
        inode_put(ip);
    }
    inode_put(dir);
    return r;
}

static int do_rename(struct inode *obase, const char *opath, struct inode *nbase, const char *npath)
{
    struct inode *od, *nd, *ip = NULL, *victim = NULL, *a;
    const char *on, *nn;
    u32 ol, nl;
    int r, owant, nwant;

    r = walk_path(obase, opath, &od, &on, &ol, &owant);
    if (r < 0) return r;
    r = walk_path(nbase, npath, &nd, &nn, &nl, &nwant);
    if (r < 0) {
        inode_put(od);
        return r;
    }
    if (ol == 0 || nl == 0 || is_dots(on, ol) || is_dots(nn, nl)) r = -N2D_EBUSY;
    else if (nl > NAME_MAX_) r = -N2D_ENAMETOOLONG;
    else r = lookup_child(od, on, ol, &ip);
    if (r < 0) goto out;
    r = lookup_child(nd, nn, nl, &victim);
    if (r < 0 && r != -N2D_ENOENT) goto out;
    r = 0;
    if (ip->sb != od->sb || (victim && victim->sb != nd->sb)) r = -N2D_EBUSY;
    else if (od->sb != nd->sb) r = -N2D_EXDEV;
    else if (od->sb->readonly) r = -N2D_EROFS;
    else if (!od->sb->ops->rename) r = -N2D_EPERM;
    else if ((owant || nwant) && !is_dir(ip)) r = -N2D_ENOTDIR;
    else if (nd->nlink == 0) r = -N2D_ENOENT;
    if (r < 0 || victim == ip) goto out;
    if (is_dir(ip))
        for (a = nd; a; a = a->parent)
            if (a == ip) r = -N2D_EINVAL;       /* into itself */
    if (r == 0 && victim) {
        if (is_dir(victim) && !is_dir(ip)) r = -N2D_EISDIR;
        else if (!is_dir(victim) && is_dir(ip)) r = -N2D_ENOTDIR;
        else if (is_dir(victim)) r = dir_empty(victim);
    }
    if (r == 0) r = od->sb->ops->rename(od, on, ol, nd, nn, nl, ip, victim);
    if (r == 0 && is_dir(ip)) dir_attach(ip, nd, nn, nl);
out:
    if (ip) inode_put(ip);
    if (victim) inode_put(victim);
    inode_put(od);
    inode_put(nd);
    return r;
}

/* ---- regular files and directories as open files ---- */

static int reg_read(struct file *f, u32 ubuf, u32 n)
{
    struct inode *ip = f->inode;
    u32 done = 0;

    if (is_dir(ip)) return -N2D_EISDIR;
    while (done < n) {
        u32 chunk = min_u32(n - done, PAGE_SIZE - ((ubuf + done) & PAGE_MASK));
        void *k = vm_pin(cur->vm, ubuf + done, 1);
        int r = k ? ip->sb->ops->read(ip, f->pos, k, chunk) : -N2D_EFAULT;
        if (r < 0) return done ? (int)done : r;
        f->pos += (u32)r;
        done += (u32)r;
        if ((u32)r < chunk) break;
    }
    return (int)done;
}

static int reg_write(struct file *f, u32 ubuf, u32 n)
{
    struct inode *ip = f->inode;
    u32 done = 0;

    if (f->flags & N2D_O_APPEND) f->pos = ip->size;
    if (f->pos > 0x7fffffffu - n) return -N2D_EFBIG;
    while (done < n) {
        u32 chunk = min_u32(n - done, PAGE_SIZE - ((ubuf + done) & PAGE_MASK));
        const void *k = vm_pin(cur->vm, ubuf + done, 0);
        int r = k ? ip->sb->ops->write(ip, f->pos, k, chunk) : -N2D_EFAULT;
        if (r < 0) return done ? (int)done : r;
        f->pos += (u32)r;
        done += (u32)r;
        if ((u32)r < chunk) break;
    }
    return (int)done;
}

static const struct fileops reg_ops = {
    .read = reg_read, .write = reg_write, .seekable = 1
};

static void inode_to_stat(struct inode *ip, struct n2d_stat *st)
{
    memset(st, 0, sizeof *st);
    st->st_dev = ip->sb->dev;
    st->st_ino = ip->ino;
    st->st_mode = ip->mode;
    st->st_nlink = ip->nlink;
    st->st_rdev = is_dev(ip) ? ip->rdev + 1 : 0;
    st->st_size = ip->size;
    if (is_dev(ip) && device_get(ip->rdev) && device_get(ip->rdev)->size) st->st_size = device_get(ip->rdev)->size();
    st->st_blksize = PAGE_SIZE;
    st->st_blocks = ip->sb->counts_blocks ? ip->blocks : (st->st_size + 511) / 512;
    st->st_atime_sec = ip->atime;
    st->st_mtime_sec = ip->mtime;
    st->st_ctime_sec = ip->ctime;
}

/* Turn an inode reference into an open file; consumes the reference. */
static int open_inode(struct inode *ip, u32 flags, struct file **out)
{
    struct file *f;
    u32 acc = flags & N2D_O_ACCMODE;
    int r = 0;

    if (acc == 3) r = -N2D_EINVAL;
    else if (is_dir(ip) && (acc != N2D_O_RDONLY || (flags & N2D_O_TRUNC))) r = -N2D_EISDIR;
    else if (!is_dir(ip) && (flags & N2D_O_DIRECTORY)) r = -N2D_ENOTDIR;
    else if (is_reg(ip) && acc != N2D_O_RDONLY && ip->sb->readonly) r = -N2D_EROFS;
    else if (is_reg(ip) && (flags & N2D_O_TRUNC) && acc != N2D_O_RDONLY) r = ip->sb->ops->truncate(ip, 0);
    if (r < 0) {
        inode_put(ip);
        return r;
    }
    f = file_alloc(&reg_ops, flags & (N2D_O_ACCMODE | N2D_O_APPEND | N2D_O_NONBLOCK));
    if (!f) {
        inode_put(ip);
        return -N2D_ENFILE;
    }
    f->inode = ip;
    if (is_dev(ip)) {
        const struct device *d = device_get(ip->rdev);
        f->ops = d ? d->ops : &reg_ops;
        r = !d ? -N2D_ENXIO : d->open ? d->open(f) : 0;
        if (r < 0) {
            f->ops = &reg_ops;              /* never opened: no release */
            file_close(f);
            return r;
        }
    }
    *out = f;
    return 0;
}

int vfs_open_console(struct proc *p)
{
    struct inode *ip;
    struct file *f;
    int r = path_lookup(root, "/dev/console", &ip);
    if (r < 0) return r;
    r = open_inode(ip, N2D_O_RDWR, &f);
    if (r < 0) return r;
    p->fd[0].file = f;
    p->fd[1].file = file_ref(f);
    p->fd[2].file = file_ref(f);
    return 0;
}

/* ---- system calls on paths ---- */

struct pathbuf { char s[PATH_MAX_]; };

/* Fetch a user path and the directory it is relative to. */
static int get_path(int dirfd, u32 upath, struct pathbuf **buf, struct inode **base)
{
    struct pathbuf *b = kmalloc(sizeof *b);
    int r;

    if (!b) return -N2D_ENOMEM;
    r = copy_str_from_user(b->s, upath, sizeof b->s);
    if (r >= 0) {
        r = 0;
        *base = cur->cwd;
        if (b->s[0] != '/' && dirfd != N2D_AT_FDCWD) {
            struct file *f = fd_get((u32)dirfd);
            if (!f) r = -N2D_EBADF;
            else if (!f->inode || !is_dir(f->inode)) r = -N2D_ENOTDIR;
            else *base = f->inode;
        }
    }
    if (r < 0) {
        kfree(b);
        return r;
    }
    *buf = b;
    return 0;
}

int sys_openat_k(int dirfd, u32 upath, u32 flags, u32 mode)
{
    struct pathbuf *p;
    struct inode *base, *ip;
    struct file *f;
    int r = get_path(dirfd, upath, &p, &base);

    if (r < 0) return r;
    if (flags & N2D_O_CREAT)
        r = make_node(base, p->s, N2D_S_IFREG | (mode & 0777), (flags & N2D_O_EXCL) != 0, &ip);
    else
        r = path_lookup(base, p->s, &ip);
    kfree(p);
    if (r < 0) return r;
    if ((flags & N2D_O_CREAT) && is_dir(ip)) {
        inode_put(ip);
        return -N2D_EISDIR;
    }
    r = open_inode(ip, flags, &f);
    if (r < 0) return r;
    return fd_install(f, flags & N2D_O_CLOEXEC, 0);
}

int sys_mkdirat_k(int dirfd, u32 upath, u32 mode)
{
    struct pathbuf *p;
    struct inode *base, *ip;
    int r = get_path(dirfd, upath, &p, &base);

    if (r < 0) return r;
    r = make_node(base, p->s, N2D_S_IFDIR | (mode & 0777), 1, &ip);
    kfree(p);
    if (r == 0) inode_put(ip);
    return r;
}

int sys_unlinkat_k(int dirfd, u32 upath, u32 flags)
{
    struct pathbuf *p;
    struct inode *base;
    int r;

    if (flags & ~(u32)N2D_AT_REMOVEDIR) return -N2D_EINVAL;
    r = get_path(dirfd, upath, &p, &base);
    if (r < 0) return r;
    r = do_unlink(base, p->s, flags != 0);
    kfree(p);
    return r;
}

int sys_renameat_k(int odirfd, u32 uold, int ndirfd, u32 unew)
{
    struct pathbuf *o, *n;
    struct inode *ob, *nb;
    int r = get_path(odirfd, uold, &o, &ob);

    if (r < 0) return r;
    r = get_path(ndirfd, unew, &n, &nb);
    if (r == 0) {
        r = do_rename(ob, o->s, nb, n->s);
        kfree(n);
    }
    kfree(o);
    return r;
}

int sys_fstatat_k(int dirfd, u32 upath, u32 ust, u32 flags)
{
    struct pathbuf *p;
    struct inode *base, *ip;
    struct n2d_stat st;
    int r;

    if (flags) return -N2D_EINVAL;
    r = get_path(dirfd, upath, &p, &base);
    if (r < 0) return r;
    r = path_lookup(base, p->s, &ip);
    kfree(p);
    if (r < 0) return r;
    inode_to_stat(ip, &st);
    inode_put(ip);
    return copy_to_user(ust, &st, sizeof st);
}

int sys_fstat_k(u32 fd, u32 ust)
{
    struct file *f = fd_get(fd);
    struct n2d_stat st;

    if (!f) return -N2D_EBADF;
    if (f->inode) {
        inode_to_stat(f->inode, &st);
    } else {
        memset(&st, 0, sizeof st);
        st.st_mode = N2D_S_IFIFO | 0600;
        st.st_nlink = 1;
        st.st_blksize = PAGE_SIZE;
    }
    return copy_to_user(ust, &st, sizeof st);
}

int sys_ftruncate_k(u32 fd, int len)
{
    struct file *f = fd_get(fd);

    if (!f) return -N2D_EBADF;
    if (len < 0) return -N2D_EINVAL;
    if (!f->inode || !is_reg(f->inode) || (f->flags & N2D_O_ACCMODE) == N2D_O_RDONLY) return -N2D_EINVAL;
    return f->inode->sb->ops->truncate(f->inode, (u32)len);
}

int sys_fsync_k(u32 fd)
{
    struct file *f = fd_get(fd);

    if (!f) return -N2D_EBADF;
    if (!f->inode) return -N2D_EINVAL;
    if ((f->inode->mode & N2D_S_IFMT) == N2D_S_IFBLK) return blk_flush();
    if (!f->inode->sb->ops->sync) return 0;
    return f->inode->sb->ops->sync(f->inode->sb, f->inode);
}

int sys_chdir_k(u32 upath)
{
    struct pathbuf *p;
    struct inode *base, *ip;
    int r = get_path(N2D_AT_FDCWD, upath, &p, &base);

    if (r < 0) return r;
    r = path_lookup(base, p->s, &ip);
    kfree(p);
    if (r < 0) return r;
    if (!is_dir(ip)) {
        inode_put(ip);
        return -N2D_ENOTDIR;
    }
    inode_put(cur->cwd);
    cur->cwd = ip;
    return 0;
}

/* Returns the length including the NUL. */
int sys_getcwd_k(u32 ubuf, u32 size)
{
    char *b = kmalloc(PATH_MAX_);
    u32 at = PATH_MAX_ - 1, n;
    struct inode *ip;
    int r;

    if (!b) return -N2D_ENOMEM;
    b[at] = 0;
    for (ip = cur->cwd; ip->parent; ip = ip->parent) {
        n = str_len(ip->name);
        if (n + 1 > at) {
            kfree(b);
            return -N2D_ENAMETOOLONG;
        }
        at -= n;
        memcpy(b + at, ip->name, n);
        b[--at] = '/';
    }
    if (at == PATH_MAX_ - 1) b[--at] = '/';
    n = PATH_MAX_ - at;
    if (cur->cwd->nlink == 0) r = -N2D_ENOENT;
    else if (n > size) r = -N2D_ERANGE;
    else r = copy_to_user(ubuf, b + at, n);
    kfree(b);
    return r < 0 ? r : (int)n;
}

/* pos: 0 = ".", 1 = "..", then the file system's cookies shifted by 2. */
int sys_getdents_k(u32 fd, u32 ubuf, u32 n)
{
    struct file *f = fd_get(fd);
    struct vdirent *de;
    struct inode *dir;
    u32 done = 0;
    int r = 0;

    if (!f) return -N2D_EBADF;
    if (!f->inode || !is_dir(f->inode)) return -N2D_ENOTDIR;
    dir = f->inode;
    de = kmalloc(sizeof *de);
    if (!de) return -N2D_ENOMEM;
    for (;;) {
        u32 cookie = f->pos >= 2 ? f->pos - 2 : 0, next, len, rec;
        struct n2d_dirent h;

        if (f->pos < 2) {
            struct inode *t = f->pos == 1 && dir->parent ? dir->parent : dir;
            de->ino = t->ino;
            de->mode = N2D_S_IFDIR;
            str_copy(de->name, f->pos ? ".." : ".", sizeof de->name);
            next = f->pos + 1;
        } else {
            r = dir->sb->ops->readdir(dir, &cookie, de);
            if (r <= 0) break;
            next = cookie + 2;
        }
        len = str_len(de->name);
        rec = (7 + len + 1 + 7) & ~7u;
        if (done + rec > n) {
            r = done ? 0 : -N2D_EINVAL;
            break;
        }
        h.d_ino = de->ino;
        h.d_reclen = (unsigned short)rec;
        h.d_type = (unsigned char)(de->mode >> 12);
        r = copy_to_user(ubuf + done, &h, 7);
        if (r == 0) r = copy_to_user(ubuf + done + 7, de->name, len + 1);
        if (r == 0) r = zero_user(ubuf + done + 7 + len + 1, rec - (7 + len + 1));
        if (r < 0) break;
        done += rec;
        f->pos = next;
    }
    kfree(de);
    return done ? (int)done : r;
}

/* ---- links, attributes, file system size ---- */

static int do_link(struct inode *obase, const char *opath, struct inode *nbase, const char *npath)
{
    struct inode *ip, *dir, *there;
    const char *name;
    u32 len;
    int r, want_dir;

    r = path_lookup(obase, opath, &ip);
    if (r < 0) return r;
    r = walk_path(nbase, npath, &dir, &name, &len, &want_dir);
    if (r < 0) {
        inode_put(ip);
        return r;
    }
    r = len == 0 ? -N2D_EEXIST : lookup_child(dir, name, len, &there);
    if (r == 0) {
        inode_put(there);
        r = -N2D_EEXIST;
    } else if (r == -N2D_ENOENT && len != 0) {
        if (want_dir) r = -N2D_ENOENT;
        else if (is_dir(ip)) r = -N2D_EPERM;
        else if (ip->sb != dir->sb) r = -N2D_EXDEV;
        else if (dir->sb->readonly) r = -N2D_EROFS;
        else if (dir->nlink == 0) r = -N2D_ENOENT;
        else if (!dir->sb->ops->link) r = -N2D_EPERM;
        else r = dir->sb->ops->link(dir, name, len, ip);
    }
    inode_put(dir);
    inode_put(ip);
    return r;
}

int sys_linkat_k(int odirfd, u32 uold, int ndirfd, u32 unew, u32 flags)
{
    struct pathbuf *o, *n;
    struct inode *ob, *nb;
    int r;

    if (flags) return -N2D_EINVAL;
    r = get_path(odirfd, uold, &o, &ob);
    if (r < 0) return r;
    r = get_path(ndirfd, unew, &n, &nb);
    if (r == 0) {
        r = do_link(ob, o->s, nb, n->s);
        kfree(n);
    }
    kfree(o);
    return r;
}

static int set_attr(struct inode *ip, u32 mask, u32 mode, s64 atime, s64 mtime)
{
    if (ip->sb->readonly) return -N2D_EROFS;
    if (!ip->sb->ops->setattr) return -N2D_EPERM;
    return ip->sb->ops->setattr(ip, mask, mode, atime, mtime);
}

static int lookup_user_path(int dirfd, u32 upath, struct inode **out)
{
    struct pathbuf *p;
    struct inode *base;
    int r = get_path(dirfd, upath, &p, &base);

    if (r < 0) return r;
    r = path_lookup(base, p->s, out);
    kfree(p);
    return r;
}

int sys_fchmodat_k(int dirfd, u32 upath, u32 mode, u32 flags)
{
    struct inode *ip;
    int r;

    if (flags) return -N2D_EINVAL;
    r = lookup_user_path(dirfd, upath, &ip);
    if (r < 0) return r;
    r = set_attr(ip, ATTR_MODE, mode & 07777, 0, 0);
    inode_put(ip);
    return r;
}

/* With a NULL path, the file of descriptor dirfd. */
int sys_utimensat_k(int dirfd, u32 upath, u32 utimes, u32 flags)
{
    static const u32 bit[2] = { ATTR_ATIME, ATTR_MTIME };
    struct n2d_timespec ts[2];
    struct inode *ip;
    s64 t[2];
    u32 mask = 0, i;
    int r;

    if (flags) return -N2D_EINVAL;
    if (utimes && copy_from_user(ts, utimes, sizeof ts) < 0) return -N2D_EFAULT;
    for (i = 0; i < 2; i++) {
        t[i] = time_unix();
        if (!utimes || ts[i].tv_nsec == N2D_UTIME_NOW) {
            mask |= bit[i];
        } else if (ts[i].tv_nsec != N2D_UTIME_OMIT) {
            if ((u32)ts[i].tv_nsec > 999999999u) return -N2D_EINVAL;
            t[i] = ts[i].tv_sec;
            mask |= bit[i];
        }
    }
    if (upath) {
        r = lookup_user_path(dirfd, upath, &ip);
        if (r < 0) return r;
    } else {
        struct file *f = fd_get((u32)dirfd);
        if (!f || !f->inode) return -N2D_EBADF;
        ip = inode_ref(f->inode);
    }
    r = mask ? set_attr(ip, mask, 0, t[0], t[1]) : 0;
    inode_put(ip);
    return r;
}

int sys_statfs_k(u32 upath, u32 ubuf)
{
    struct n2d_statfs st;
    struct inode *ip;
    int r = lookup_user_path(N2D_AT_FDCWD, upath, &ip);

    if (r < 0) return r;
    memset(&st, 0, sizeof st);
    st.f_bsize = PAGE_SIZE;
    st.f_namemax = NAME_MAX_;
    if (ip->sb->ops->statfs) r = ip->sb->ops->statfs(ip->sb, &st);
    inode_put(ip);
    return r < 0 ? r : copy_to_user(ubuf, &st, sizeof st);
}
