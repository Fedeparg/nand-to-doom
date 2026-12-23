/* Streams over named files, positioning and buffer control. */
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include "stdio_impl.h"

void __file_init(FILE *f, int fd, int flags, int mode, unsigned char *buf, size_t cap)
{
    memset(f, 0, sizeof *f);
    f->fd = fd;
    f->flags = flags;
    f->mode = mode;
    f->buf = buf;
    f->cap = cap;
}

/* Returns the stream flags for an fopen mode, or 0 if the mode is invalid. */
int __parse_mode(const char *mode, int *oflags)
{
    int flags, o;
    const char *p;

    switch (mode[0]) {
    case 'r': flags = F_CANREAD; o = O_RDONLY; break;
    case 'w': flags = F_CANWRITE; o = O_WRONLY | O_CREAT | O_TRUNC; break;
    case 'a': flags = F_CANWRITE | F_APPEND; o = O_WRONLY | O_CREAT | O_APPEND; break;
    default: return 0;
    }
    for (p = mode + 1; *p; p++) {
        if (*p == '+') {
            flags |= F_CANREAD | F_CANWRITE;
            o = (o & ~O_ACCMODE) | O_RDWR;
        } else if (*p == 'x') {
            o |= O_EXCL;
        }
    }
    *oflags = o;
    return flags | F_OPEN;
}

/* Attach fd to f (NULL: allocate one). */
static FILE *attach(FILE *f, int fd, int flags)
{
    unsigned char *buf;
    int heap = 0;

    if (!f) {
        f = malloc(sizeof *f);
        if (!f)
            return NULL;
        heap = F_HEAP;
    }
    buf = malloc(BUFSIZ);
    __file_init(f, fd, flags | heap | (buf ? F_OWNBUF : 0),
                buf ? MODE_AUTO : _IONBF, buf, buf ? BUFSIZ : 0);
    if (f != stdin && f != stdout && f != stderr) {
        f->next = __open_files;
        __open_files = f;
    }
    __stdio_use();
    return f;
}

FILE *fdopen(int fd, const char *mode)
{
    int o, now, flags = __parse_mode(mode, &o);

    if (!flags) {
        errno = EINVAL;
        return NULL;
    }
    if (flags & F_APPEND) {
        now = fcntl(fd, F_GETFL);
        if (now < 0 || (!(now & O_APPEND) && fcntl(fd, F_SETFL, now | O_APPEND) < 0))
            return NULL;
    }
    return attach(NULL, fd, flags);
}

FILE *fopen(const char *path, const char *mode)
{
    int o, fd, flags = __parse_mode(mode, &o);
    FILE *f;

    if (!flags) {
        errno = EINVAL;
        return NULL;
    }
    fd = open(path, o, 0666);
    if (fd < 0)
        return NULL;
    f = attach(NULL, fd, flags);
    if (!f)
        close(fd);
    return f;
}

/* Flush, close the descriptor and release the buffer; keeps the FILE. */
static int shut(FILE *f)
{
    struct __file **pp;
    int r = fflush(f);

    if (close(f->fd) < 0)
        r = EOF;
    if (f->flags & F_OWNBUF)
        free(f->buf);
    for (pp = &__open_files; *pp; pp = &(*pp)->next)
        if (*pp == f) {
            *pp = f->next;
            break;
        }
    return r;
}

int fclose(FILE *f)
{
    int r = shut(f), heap = f->flags & F_HEAP;

    f->flags = 0;
    f->buf = NULL;
    f->cap = f->rpos = f->rend = f->wlen = 0;
    f->nunget = 0;
    if (heap)
        free(f);
    return r;
}

FILE *freopen(const char *path, const char *mode, FILE *f)
{
    int o, fd, heap = f->flags & F_HEAP, flags = __parse_mode(mode, &o);

    shut(f);
    f->flags = heap;
    if (!path || !flags) {
        errno = EINVAL;
        fd = -1;
    } else {
        fd = open(path, o, 0666);
    }
    if (fd < 0) {
        if (heap)
            free(f);
        return NULL;
    }
    attach(f, fd, flags);
    f->flags |= heap;
    return f;
}

int setvbuf(FILE *f, char *buf, int mode, size_t size)
{
    if (mode != _IOFBF && mode != _IOLBF && mode != _IONBF)
        return -1;
    if (f->wlen || f->rend)
        return -1;
    if (mode != _IONBF) {
        unsigned char *b = (unsigned char *)buf;
        int own = 0;
        if (!b) {
            if (!size)
                size = BUFSIZ;
            b = malloc(size);
            if (!b)
                return -1;
            own = F_OWNBUF;
        }
        if (!size)
            return -1;
        if (f->flags & F_OWNBUF)
            free(f->buf);
        f->flags = (f->flags & ~F_OWNBUF) | own;
        f->buf = b;
        f->cap = size;
    } else {
        if (f->flags & F_OWNBUF)
            free(f->buf);
        f->flags &= ~F_OWNBUF;
        f->buf = &f->one;
        f->cap = 1;
    }
    f->mode = mode;
    return 0;
}

void setbuf(FILE *f, char *buf)
{
    setvbuf(f, buf, buf ? _IOFBF : _IONBF, BUFSIZ);
}

int fseek(FILE *f, long off, int whence)
{
    if (whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END) {
        errno = EINVAL;
        return -1;
    }
    if (f->flags & F_WRITING) {
        if (__fflush_write(f))
            return -1;
        f->flags &= ~F_WRITING;
    } else if (whence == SEEK_CUR) {
        off -= (long)(f->rend - f->rpos) + f->nunget;
    }
    if (lseek(f->fd, off, whence) < 0)
        return -1;
    f->rpos = f->rend = 0;
    f->nunget = 0;
    f->flags &= ~F_EOF;
    return 0;
}

long ftell(FILE *f)
{
    long pos;

    if ((f->flags & F_WRITING) && (f->flags & F_APPEND) && __fflush_write(f))
        return -1;
    pos = lseek(f->fd, 0, SEEK_CUR);
    if (pos < 0)
        return -1;
    if (f->flags & F_WRITING)
        return pos + (long)f->wlen;
    return pos - (long)(f->rend - f->rpos) - f->nunget;
}

void rewind(FILE *f)
{
    fseek(f, 0, SEEK_SET);
    f->flags &= ~F_ERR;
}

int fgetpos(FILE *f, fpos_t *pos)
{
    long p = ftell(f);
    if (p < 0)
        return -1;
    *pos = p;
    return 0;
}

int fsetpos(FILE *f, const fpos_t *pos)
{
    return fseek(f, *pos, SEEK_SET);
}

void clearerr(FILE *f) { f->flags &= ~(F_EOF | F_ERR); }
int feof(FILE *f) { return (f->flags & F_EOF) != 0; }
int ferror(FILE *f) { return (f->flags & F_ERR) != 0; }
int fileno(FILE *f) { return f->fd; }
