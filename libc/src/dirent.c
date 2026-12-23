#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <n2d/abi.h>
#include "sys.h"

struct __dir {
    int fd;
    long pos, len;
    struct dirent ent;
    union {
        unsigned int align;
        unsigned char bytes[2048];
    } buf;
};

DIR *opendir(const char *path)
{
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR *d;

    if (fd < 0)
        return NULL;
    d = malloc(sizeof *d);
    if (!d) {
        close(fd);
        return NULL;
    }
    d->fd = fd;
    d->pos = d->len = 0;
    return d;
}

struct dirent *readdir(DIR *d)
{
    const struct n2d_dirent *e;

    if (d->pos >= d->len) {
        long n = __sys_getdents64(d->fd, d->buf.bytes, sizeof d->buf.bytes);
        if (n <= 0)
            return NULL;
        d->len = n;
        d->pos = 0;
    }
    e = (const struct n2d_dirent *)(const void *)(d->buf.bytes + d->pos);
    d->pos += e->d_reclen;
    d->ent.d_ino = e->d_ino;
    d->ent.d_reclen = e->d_reclen;
    d->ent.d_type = e->d_type;
    {
        size_t len = strnlen(e->d_name, sizeof d->ent.d_name - 1);
        memcpy(d->ent.d_name, e->d_name, len);
        d->ent.d_name[len] = 0;
    }
    return &d->ent;
}

void rewinddir(DIR *d)
{
    lseek(d->fd, 0, SEEK_SET);
    d->pos = d->len = 0;
}

int dirfd(DIR *d)
{
    return d->fd;
}

int closedir(DIR *d)
{
    int r = close(d->fd);
    free(d);
    return r;
}
