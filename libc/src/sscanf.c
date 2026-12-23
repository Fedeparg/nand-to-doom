#include <stdio.h>
#include "format.h"

struct strsource {
    struct __source base;
    const unsigned char *p;
};

static int str_get(struct __source *self)
{
    struct strsource *s = (struct strsource *)self;
    return *s->p ? *s->p++ : -1;
}

static void str_unget(struct __source *self, int c)
{
    struct strsource *s = (struct strsource *)self;
    (void)c;
    s->p--;
}

int vsscanf(const char *str, const char *fmt, va_list ap)
{
    struct strsource s;

    s.base.get = str_get;
    s.base.unget = str_unget;
    s.p = (const unsigned char *)str;
    return __vscan(&s.base, fmt, ap);
}

int sscanf(const char *str, const char *fmt, ...)
{
    va_list ap;
    int r;

    va_start(ap, fmt);
    r = vsscanf(str, fmt, ap);
    va_end(ap);
    return r;
}
