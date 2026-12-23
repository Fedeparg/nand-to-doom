#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "fsutil.h"
#include "util.h"

int list_names(const char *dir, struct vec *out)
{
    DIR *d = opendir(dir);
    struct dirent *e;

    if (!d)
        return -1;
    while ((e = readdir(d)) != NULL)
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
            vec_add(out, xstrdup(e->d_name));
    closedir(d);
    vec_sort(out);
    return 0;
}

static int preserve(const char *to, const struct stat *st)
{
    struct timespec ts[2];

    ts[0].tv_sec = st->st_atime;
    ts[1].tv_sec = st->st_mtime;
    ts[0].tv_nsec = ts[1].tv_nsec = 0;
    if (chmod(to, st->st_mode & 07777) || utimensat(AT_FDCWD, to, ts, 0)) {
        warn_errno(to);
        return 1;
    }
    return 0;
}

static int copy_file(const char *from, const char *to, unsigned mode)
{
    char tmp[4096];
    int in = open(from, O_RDONLY), out, status = 0;

    if (in < 0) {
        warn_errno(from);
        return 1;
    }
    out = open(to, O_WRONLY | O_CREAT | O_TRUNC, mode & 0777);
    if (out < 0) {
        warn_errno(to);
        close(in);
        return 1;
    }
    for (;;) {
        ssize_t r = read(in, tmp, sizeof tmp);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0) {
            warn_errno(from);
            status = 1;
        }
        if (r <= 0)
            break;
        if (write_all(out, tmp, (size_t)r)) {
            warn_errno(to);
            status = 1;
            break;
        }
    }
    close(in);
    if (close(out)) {
        warn_errno(to);
        status = 1;
    }
    return status;
}

char *path_into(const char *dir, const char *path)
{
    char *last = path_last(path), *r;

    /* the contents of "." and ".." go straight into dir, not into dir/.. */
    r = !strcmp(last, ".") || !strcmp(last, "..") ? xstrdup(dir) : path_join(dir, last);
    free(last);
    return r;
}

static int same_file(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

/* top: the directory that the whole copy goes to, NULL at the first level. The
 * walk may come across it, when a tree is copied into itself. */
static int copy_node(const char *from, const char *to, int flags, const struct stat *top)
{
    struct stat st, dst;

    if (stat(from, &st)) {
        warn_errno(from);
        return 1;
    }
    if (top && same_file(top, &st)) {
        warn("%s: not copied into itself", from);
        return 1;
    }
    if (!stat(to, &dst) && same_file(&dst, &st)) {
        warn("%s and %s are the same file", from, to);
        return 1;
    }
    if (S_ISDIR(st.st_mode)) {
        struct vec names = { NULL, 0, 0 };
        int i, status = 0;

        if (!(flags & COPY_RECURSIVE)) {
            warn("%s: is a directory (not copied)", from);
            return 1;
        }
        if (mkdir(to, (st.st_mode & 0777) | 0700) && errno != EEXIST) {
            warn_errno(to);
            return 1;
        }
        if (stat(to, &dst)) {
            warn_errno(to);
            return 1;
        }
        if (!S_ISDIR(dst.st_mode)) {
            warn("%s: not a directory", to);
            return 1;
        }
        if (list_names(from, &names)) {
            warn_errno(from);
            return 1;
        }
        for (i = 0; i < names.n; i++) {
            char *f = path_join(from, names.v[i]), *t = path_join(to, names.v[i]);
            status |= copy_node(f, t, flags, top ? top : &dst);
            free(f);
            free(t);
        }
        vec_free(&names);
        if (flags & COPY_PRESERVE)
            status |= preserve(to, &st);
        return status;
    }
    if (S_ISCHR(st.st_mode) && (flags & COPY_RECURSIVE)) {
        warn("%s: device not copied", from);
        return 1;
    }
    if (copy_file(from, to, (unsigned)st.st_mode))
        return 1;
    return (flags & COPY_PRESERVE) && S_ISREG(st.st_mode) ? preserve(to, &st) : 0;
}

int copy_tree(const char *from, const char *to, int flags) { return copy_node(from, to, flags, NULL); }

int remove_tree(const char *path, int force)
{
    struct stat st;
    int status = 0;

    if (stat(path, &st)) {
        if (force && errno == ENOENT)
            return 0;
        warn_errno(path);
        return 1;
    }
    if (S_ISDIR(st.st_mode)) {
        struct vec names = { NULL, 0, 0 };
        int i;
        if (list_names(path, &names)) {
            warn_errno(path);
            return 1;
        }
        for (i = 0; i < names.n; i++) {
            char *p = path_join(path, names.v[i]);
            status |= remove_tree(p, force);
            free(p);
        }
        vec_free(&names);
        if (rmdir(path)) {
            warn_errno(path);
            return 1;
        }
    } else if (unlink(path)) {
        warn_errno(path);
        return 1;
    }
    return status;
}
