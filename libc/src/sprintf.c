#include <stdio.h>
#include <string.h>
#include "format.h"

struct strsink {
    struct __sink base;
    char *buf;
    size_t cap;     /* room for characters, excluding the terminator */
};

static void str_write(struct __sink *self, const char *p, size_t n)
{
    struct strsink *s = (struct strsink *)self;

    if (self->count < s->cap) {
        size_t room = s->cap - self->count;
        memcpy(s->buf + self->count, p, n < room ? n : room);
    }
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    struct strsink s;
    int r;

    s.base.write = str_write;
    s.base.count = 0;
    s.buf = buf;
    s.cap = size ? size - 1 : 0;
    r = __vformat(&s.base, fmt, ap);
    if (size)
        buf[s.base.count < s.cap ? s.base.count : s.cap] = 0;
    return r;
}

int snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    int r;

    va_start(ap, fmt);
    r = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return r;
}

int vsprintf(char *buf, const char *fmt, va_list ap)
{
    return vsnprintf(buf, (size_t)0x7fffffff, fmt, ap);
}

int sprintf(char *buf, const char *fmt, ...)
{
    va_list ap;
    int r;

    va_start(ap, fmt);
    r = vsprintf(buf, fmt, ap);
    va_end(ap);
    return r;
}
