/* Buffered streams: the core used by every other stdio file. */
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include "stdio_impl.h"
#include "libc_impl.h"

static unsigned char in_buf[BUFSIZ], out_buf[BUFSIZ];

static struct __file std_in = { 0, F_CANREAD | F_OPEN, MODE_AUTO, in_buf, BUFSIZ,
                                0, 0, 0, 0, { 0 }, 0, NULL };
static struct __file std_out = { 1, F_CANWRITE | F_OPEN, MODE_AUTO, out_buf, BUFSIZ,
                                 0, 0, 0, 0, { 0 }, 0, NULL };
static struct __file std_err = { 2, F_CANWRITE | F_OPEN, _IONBF, NULL, 0,
                                 0, 0, 0, 0, { 0 }, 0, NULL };

FILE *stdin = &std_in;
FILE *stdout = &std_out;
FILE *stderr = &std_err;
struct __file *__open_files;

static void stdio_exit(void)
{
    struct __file *f;

    __fflush_write(&std_out);
    __fflush_write(&std_err);
    for (f = __open_files; f; f = f->next)
        if (f->flags & F_WRITING)
            __fflush_write(f);
}

void __stdio_use(void)
{
    __stdio_exit_hook = stdio_exit;
}

static void settle_mode(FILE *f)
{
    if (f->mode == MODE_AUTO) {
        int saved = errno;
        f->mode = isatty(f->fd) ? _IOLBF : _IOFBF;
        errno = saved;
    }
    if (f->mode == _IONBF || !f->buf) {
        f->buf = &f->one;
        f->cap = 1;
    }
}

static size_t write_all(FILE *f, const unsigned char *p, size_t n)
{
    size_t done = 0;

    while (done < n) {
        ssize_t r = write(f->fd, p + done, n - done);
        if (r <= 0) {
            if (r < 0 && errno == EINTR)
                continue;
            f->flags |= F_ERR;
            break;
        }
        done += (size_t)r;
    }
    return done;
}

int __fflush_write(FILE *f)
{
    size_t n = f->wlen;

    if (!n)
        return 0;
    f->wlen = 0;
    return write_all(f, f->buf, n) == n ? 0 : EOF;
}

/* Move the file offset back to what the program has consumed. Fails on pipes
 * and terminals. */
static int unread(FILE *f)
{
    long back = (long)(f->rend - f->rpos) + f->nunget;
    int saved = errno;

    if (back && lseek(f->fd, -back, SEEK_CUR) < 0) {
        errno = saved;
        return -1;
    }
    f->rpos = f->rend = 0;
    f->nunget = 0;
    return 0;
}

int __prepare_write(FILE *f)
{
    if (!(f->flags & F_CANWRITE)) {
        errno = EBADF;
        f->flags |= F_ERR;
        return EOF;
    }
    __stdio_use();
    if (f->flags & F_WRITING)
        return 0;
    if ((f->rend || f->nunget) && unread(f)) {
        /* direction change on an unseekable stream: the input is lost */
        f->rpos = f->rend = 0;
        f->nunget = 0;
    }
    settle_mode(f);
    f->flags |= F_WRITING;
    return 0;
}

int __prepare_read(FILE *f)
{
    if (!(f->flags & F_CANREAD)) {
        errno = EBADF;
        f->flags |= F_ERR;
        return EOF;
    }
    __stdio_use();
    if (f->flags & F_WRITING) {
        if (__fflush_write(f))
            return EOF;
        f->flags &= ~F_WRITING;
    }
    settle_mode(f);
    return 0;
}

size_t __fwrite_bytes(const void *p, size_t n, FILE *f)
{
    const unsigned char *s = p;
    size_t done = 0;
    int newline = 0;

    if (!n || __prepare_write(f))
        return 0;
    if (f->mode == _IONBF)
        return write_all(f, s, n);
    if (f->mode == _IOLBF)
        newline = memchr(s, '\n', n) != NULL;
    while (done < n) {
        size_t room = f->cap - f->wlen, k = n - done;
        if (!f->wlen && k >= f->cap)
            return done + write_all(f, s + done, k);
        if (k > room)
            k = room;
        memcpy(f->buf + f->wlen, s + done, k);
        f->wlen += k;
        done += k;
        if (f->wlen == f->cap && __fflush_write(f))
            return done - k;
    }
    if (newline && __fflush_write(f))
        return 0;
    return n;
}

int fflush(FILE *f)
{
    if (!f) {
        int r = 0;
        struct __file *g;
        if (std_out.flags & F_WRITING)
            r |= __fflush_write(&std_out);
        if (std_err.flags & F_WRITING)
            r |= __fflush_write(&std_err);
        for (g = __open_files; g; g = g->next)
            if (g->flags & F_WRITING)
                r |= __fflush_write(g);
        return r ? EOF : 0;
    }
    if (f->flags & F_WRITING)
        return __fflush_write(f);
    if (f->rend || f->nunget)
        unread(f);      /* keeps the buffer if the stream cannot seek */
    return 0;
}
