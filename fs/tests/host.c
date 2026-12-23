/* Mirror the operations of the driver in a directory of the host's own file
 * system: an independent judge for the model's POSIX semantics. */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "driver.h"

void host_begin(struct world *w)
{
    CHECK(w->hostdir);
}

/* fd of a directory of the model, or -1 if it has no path. */
static int dir_fd(struct world *w, int dir)
{
    int up, fd, p, s;
    if (dir == M_ROOT)
        return open(w->hostdir, O_RDONLY | O_DIRECTORY);
    if (!w->m.n[dir].used || !m_is_dir(&w->m, dir) || w->m.n[dir].nlink == 0)
        return -1;
    up = dir_fd(w, w->m.n[dir].parent);
    CHECK(up >= 0);
    for (p = 0; p < w->m.n[w->m.n[dir].parent].npages; p++)
        for (s = 0; s < w->m.n[w->m.n[dir].parent].pages[p].nslots; s++) {
            struct mslot *e = &w->m.n[w->m.n[dir].parent].pages[p].slot[s];
            if (e->node == dir) {
                fd = openat(up, e->name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
                if (fd < 0)
                    DIE("host: cannot open directory '%s': errno %d", e->name, errno);
                close(up);
                return fd;
            }
        }
    DIE("host: node %d has no name", dir);
}

/* Some name of a node, except (not_dir, not_name). */
static const char *name_of(struct world *w, int node, int not_dir, const char *not_name, int *dir)
{
    int i, p, s;
    for (i = 0; i < w->m.cap; i++)
        for (p = 0; p < w->m.n[i].npages; p++)
            for (s = 0; s < w->m.n[i].pages[p].nslots; s++) {
                struct mslot *e = &w->m.n[i].pages[p].slot[s];
                if (e->node == node && w->m.n[i].nlink && !(i == not_dir && strcmp(e->name, not_name) == 0)) {
                    *dir = i;
                    return e->name;
                }
            }
    return 0;
}

static int plain(const char *s, int len)
{
    return len > 0 && !strchr(s, '/') && strcmp(s, ".") != 0 && strcmp(s, "..") != 0;
}

void host_op(struct world *w, int op, long want, int node, int dir, const char *name, int len, int dir2,
             const char *name2, int len2, uint32_t off, uint32_t n, uint32_t mode)
{
    int fd = -1, fd2 = -1, f = -1, d2;
    long got = 0;
    const char *nm;

    (void)mode;
    if (want == -N2D_ENOSPC)
        return;
    switch (op) {
    case OP_CREATE: case OP_MKDIR: case OP_SYMLINK: case OP_LINK: case OP_UNLINK: case OP_RMDIR: case OP_RENAME:
        if (!plain(name, len) || (op == OP_RENAME && !plain(name2, len2)))
            return;
        fd = dir_fd(w, dir);
        if (fd < 0)
            return;
        break;
    default:
        break;
    }
    errno = 0;
    switch (op) {
    case OP_CREATE:
        f = openat(fd, name, O_CREAT | O_EXCL | O_RDWR, 0600);
        got = f < 0 ? -errno : 0;
        break;
    case OP_MKDIR:
        got = mkdirat(fd, name, 0700) ? -errno : 0;
        break;
    case OP_SYMLINK:
        if (n == 0 || n > 4095)
            goto out;
        w->wbuf[0] = 0;
        {
            char *t = malloc(n + 1);
            uint32_t i;
            for (i = 0; i < n; i++)
                t[i] = (char)('a' + (i + w->ops) % 26);
            t[n] = 0;
            got = symlinkat(t, fd, name) ? -errno : 0;
            free(t);
        }
        break;
    case OP_LINK:
        nm = node == M_ROOT ? 0 : name_of(w, node, want == 0 ? dir : -1, name, &d2);
        if (!nm)
            goto out;
        fd2 = dir_fd(w, d2);
        got = linkat(fd2, nm, fd, name, 0) ? -errno : 0;
        if (want == -N2D_EPERM && (got == -EEXIST || got == -ENAMETOOLONG))
            got = want;            /* Linux looks at the new name first */
        break;
    case OP_UNLINK:
        got = unlinkat(fd, name, 0) ? -errno : 0;
        break;
    case OP_RMDIR:
        got = unlinkat(fd, name, AT_REMOVEDIR) ? -errno : 0;
        break;
    case OP_RENAME:
        fd2 = dir_fd(w, dir2);
        if (fd2 < 0)
            goto out;
        got = renameat(fd, name, fd2, name2) ? -errno : 0;
        if (want == -N2D_EISDIR && got == -ENOTEMPTY)
            got = want;            /* Linux checks "target is an ancestor" before the types */
        if (want == -N2D_ENAMETOOLONG && got == -ENOENT)
            got = want;            /* both are true; Linux looks the source up first, POSIX does not say */
        break;
    case OP_WRITE: case OP_READ: case OP_TRUNC:
        if (want < 0 || (op != OP_TRUNC && n == 0))
            return;
        nm = name_of(w, node, -1, "", &d2);
        if (!nm)
            return;
        fd = dir_fd(w, d2);
        f = openat(fd, nm, O_RDWR | O_NOFOLLOW);
        if (f < 0)
            DIE("op %lu: %s: host cannot open the file: errno %d", w->ops, w->what, errno);
        if (op == OP_WRITE)
            got = pwrite(f, w->wbuf, (size_t)want, (off_t)off);
        else if (op == OP_READ)
            got = pread(f, w->rbuf, n, (off_t)off);
        else
            got = ftruncate(f, (off_t)n);
        break;
    default:
        return;
    }
    if (op <= OP_SYMLINK && want > 0)
        want = 0;
    if (got != want)
        DIE("op %lu: %s: the host says %ld, the model %ld", w->ops, w->what, got, want);
    if (op == OP_READ && got > 0 && memcmp(w->rbuf, w->wbuf, (size_t)got) != 0)
        DIE("op %lu: %s: data differs from the host", w->ops, w->what);
    w->hostops++;
out:
    if (f >= 0)
        close(f);
    if (fd2 >= 0)
        close(fd2);
    if (fd >= 0)
        close(fd);
}

static void compare_dir(struct world *w, int dir)
{
    int fd = dir_fd(w, dir), p, s, count = 0, f;
    struct dirent *e;
    struct stat st;
    DIR *dp;
    CHECK(fd >= 0);
    for (p = 0; p < w->m.n[dir].npages; p++)
        for (s = 0; s < w->m.n[dir].pages[p].nslots; s++) {
            struct mslot *sl = &w->m.n[dir].pages[p].slot[s];
            struct mnode *n;
            if (sl->node < 0)
                continue;
            count++;
            n = &w->m.n[sl->node];
            if (fstatat(fd, sl->name, &st, AT_SYMLINK_NOFOLLOW))
                DIE("host has no '%s'", sl->name);
            CHECK_EQ(st.st_mode & S_IFMT, n->mode & N2D_S_IFMT);
            if (m_is_dir(&w->m, sl->node)) {
                compare_dir(w, sl->node);
                continue;
            }
            CHECK_EQ(st.st_size, n->data->size);
            CHECK_EQ(st.st_nlink, n->nlink);
            if (m_is_reg(&w->m, sl->node)) {
                uint8_t *b = malloc(n->data->size + 1);
                f = openat(fd, sl->name, O_RDONLY);
                CHECK_EQ(read(f, b, n->data->size + 1), n->data->size);
                if (n->data->size && memcmp(b, n->data->bytes, n->data->size) != 0)
                    DIE("host contents of '%s' differ", sl->name);
                close(f);
                free(b);
            }
        }
    dp = fdopendir(fd);
    CHECK(dp);
    while ((e = readdir(dp)) != 0)
        if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0)
            count--;
    CHECK_EQ(count, 0);
    closedir(dp);
}

void host_compare(struct world *w)
{
    compare_dir(w, M_ROOT);
}
