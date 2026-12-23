/* Copy host files into an n2fs. Everything belongs to root; permission bits are kept. */
#include "common.h"

char *join(const char *a, const char *b)
{
    size_t n = strlen(a);
    char *s = malloc(n + strlen(b) + 2);
    if (!s)
        die("out of memory", 0);
    strcpy(s, a);
    if (n && s[n - 1] != '/')
        s[n++] = '/';
    strcpy(s + n, b);
    return s;
}

void copy_in_file(struct n2fs *fs, const char *host, uint32_t dir, const char *name, uint32_t mode)
{
    static unsigned char buf[65536];
    FILE *f = fopen(host, "rb");
    uint32_t ino;
    uint64_t off = 0;
    size_t n;
    int32_t w;
    int r;

    if (!f)
        die("cannot read", host);
    r = n2fs_create(fs, dir, name, strlen(name), mode, 0, 0, 0, &ino);
    if (r)
        die_err("cannot create", host, r);
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        w = n2fs_write(fs, ino, off, buf, (uint32_t)n);
        if (w != (int32_t)n)
            die_err("cannot write", host, w < 0 ? w : -N2D_ENOSPC);
        off += n;
    }
    if (ferror(f))
        die("read error", host);
    fclose(f);
}

void copy_in_tree(struct n2fs *fs, const char *host, uint32_t dir)
{
    size_t n = 0, i;
    char **names = host_list(host, &n), *path, target[N2FS_SYMLINK_MAX + 1];
    struct host_info hi;
    uint32_t ino;
    int r, len;

    if (!names)
        die("cannot read directory", host);
    for (i = 0; i < n; i++) {
        path = join(host, names[i]);
        if (host_stat(path, &hi))
            die("cannot stat", path);
        switch (hi.type) {
        case 'f':
            copy_in_file(fs, path, dir, names[i], hi.mode);
            break;
        case 'd':
            r = n2fs_mkdir(fs, dir, names[i], strlen(names[i]), hi.mode, 0, 0, &ino);
            if (r)
                die_err("cannot create", path, r);
            copy_in_tree(fs, path, ino);
            break;
        case 'l':
            len = host_readlink(path, target, sizeof target);
            if (len <= 0 || len > (int)N2FS_SYMLINK_MAX)
                die("bad symbolic link", path);
            r = n2fs_symlink(fs, dir, names[i], strlen(names[i]), target, (size_t)len, 0, 0, &ino);
            if (r)
                die_err("cannot create", path, r);
            break;
        default:
            fprintf(stderr, "%s: skipping special file %s\n", tool, path);
        }
        free(path);
        free(names[i]);
    }
    free(names);
}
