#include "stdio_impl.h"
#include "format.h"

struct filesink {
    struct __sink base;
    FILE *f;
};

static void file_write(struct __sink *self, const char *p, size_t n)
{
    __fwrite_bytes(p, n, ((struct filesink *)self)->f);
}

int vfprintf(FILE *f, const char *fmt, va_list ap)
{
    struct filesink s;
    unsigned char tmp[256];
    int r, unbuffered, old;

    if (__prepare_write(f))
        return -1;
    old = f->flags & F_ERR;     /* only an error of this call counts */
    f->flags &= ~F_ERR;
    s.base.write = file_write;
    s.base.count = 0;
    s.f = f;
    /* collect the output of one call on an unbuffered stream */
    unbuffered = f->mode == _IONBF;
    if (unbuffered) {
        f->buf = tmp;
        f->cap = sizeof tmp;
        f->mode = _IOFBF;
    }
    r = __vformat(&s.base, fmt, ap);
    if (unbuffered) {
        __fflush_write(f);
        f->buf = &f->one;
        f->cap = 1;
        f->mode = _IONBF;
    }
    if (f->flags & F_ERR)
        r = -1;
    f->flags |= old;
    return r;
}

int fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    int r;

    va_start(ap, fmt);
    r = vfprintf(f, fmt, ap);
    va_end(ap);
    return r;
}

int vprintf(const char *fmt, va_list ap)
{
    return vfprintf(stdout, fmt, ap);
}

int printf(const char *fmt, ...)
{
    va_list ap;
    int r;

    va_start(ap, fmt);
    r = vfprintf(stdout, fmt, ap);
    va_end(ap);
    return r;
}

int dprintf(int fd, const char *fmt, ...)
{
    struct __file f;
    va_list ap;
    int r;

    __file_init(&f, fd, F_CANWRITE | F_OPEN, _IONBF, NULL, 0);
    va_start(ap, fmt);
    r = vfprintf(&f, fmt, ap);
    va_end(ap);
    return r;
}
