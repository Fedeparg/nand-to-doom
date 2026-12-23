#include "stdio_impl.h"
#include "format.h"

struct filesource {
    struct __source base;
    FILE *f;
};

static int file_get(struct __source *self)
{
    return fgetc(((struct filesource *)self)->f);
}

static void file_unget(struct __source *self, int c)
{
    ungetc(c, ((struct filesource *)self)->f);
}

int vfscanf(FILE *f, const char *fmt, va_list ap)
{
    struct filesource s;

    s.base.get = file_get;
    s.base.unget = file_unget;
    s.f = f;
    return __vscan(&s.base, fmt, ap);
}

int fscanf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    int r;

    va_start(ap, fmt);
    r = vfscanf(f, fmt, ap);
    va_end(ap);
    return r;
}

int vscanf(const char *fmt, va_list ap)
{
    return vfscanf(stdin, fmt, ap);
}

int scanf(const char *fmt, ...)
{
    va_list ap;
    int r;

    va_start(ap, fmt);
    r = vfscanf(stdin, fmt, ap);
    va_end(ap);
    return r;
}
