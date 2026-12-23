#include <string.h>
#include <errno.h>
#include <unistd.h>
#include "stdio_impl.h"

/* One read(2) into dst, maintaining the flags. */
static size_t read_some(FILE *f, unsigned char *dst, size_t n)
{
    ssize_t r;

    if ((f == stdin || f->mode == _IOLBF) && stdout->mode == _IOLBF)
        __fflush_write(stdout);
    do {
        r = read(f->fd, dst, n);
    } while (r < 0 && errno == EINTR);
    if (r < 0) {
        f->flags |= F_ERR;
        return 0;
    }
    if (r == 0)
        f->flags |= F_EOF;
    return (size_t)r;
}

int fgetc(FILE *f)
{
    if (__prepare_read(f))
        return EOF;
    if (f->nunget)
        return f->unget[--f->nunget];
    if (f->rpos == f->rend) {
        size_t n;
        if (f->flags & F_EOF)
            return EOF;
        n = read_some(f, f->buf, f->cap);
        f->rpos = 0;
        f->rend = n;
        if (!n)
            return EOF;
    }
    return f->buf[f->rpos++];
}

int getc(FILE *f) { return fgetc(f); }
int getchar(void) { return fgetc(stdin); }

int ungetc(int c, FILE *f)
{
    if (c == EOF || __prepare_read(f) || f->nunget == UNGET_MAX)
        return EOF;
    f->unget[f->nunget++] = (unsigned char)c;
    f->flags &= ~F_EOF;
    return (unsigned char)c;
}

size_t fread(void *p, size_t size, size_t n, FILE *f)
{
    unsigned char *d = p;
    size_t total = size * n, done = 0;

    if (!total || __prepare_read(f))
        return 0;
    while (done < total && f->nunget)
        d[done++] = f->unget[--f->nunget];
    while (done < total) {
        size_t avail = f->rend - f->rpos, want = total - done;
        if (avail) {
            size_t k = avail < want ? avail : want;
            memcpy(d + done, f->buf + f->rpos, k);
            f->rpos += k;
            done += k;
        } else if (f->flags & F_EOF) {
            break;
        } else if (want >= f->cap) {
            size_t k = read_some(f, d + done, want);
            if (!k)
                break;
            done += k;
        } else {
            f->rpos = 0;
            f->rend = read_some(f, f->buf, f->cap);
            if (!f->rend)
                break;
        }
    }
    return done / size;
}

char *fgets(char *s, int n, FILE *f)
{
    int i = 0, c = 0, failed, old;

    if (n <= 0)
        return NULL;
    old = f->flags & F_ERR;     /* only an error of this call counts */
    f->flags &= ~F_ERR;
    while (i < n - 1) {
        c = fgetc(f);
        if (c == EOF)
            break;
        s[i++] = (char)c;
        if (c == '\n')
            break;
    }
    failed = c == EOF && (!i || (f->flags & F_ERR));
    f->flags |= old;
    if (failed)
        return NULL;
    s[i] = 0;
    return s;
}

char *gets(char *s)
{
    int i = 0, c;

    while ((c = getchar()) != EOF && c != '\n')
        s[i++] = (char)c;
    if (c == EOF && !i)
        return NULL;
    s[i] = 0;
    return s;
}
