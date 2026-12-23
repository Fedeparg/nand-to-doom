#include "text.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void text_add(struct text *t, const char *s, int len)
{
    if (len < 0) len = (int)strlen(s);
    if (t->len + len + 1 > t->cap) {
        int cap = (t->len + len + 1) * 2 + 64;
        char *p = realloc(t->s, (size_t)cap);
        if (!p) return;
        t->s = p;
        t->cap = cap;
    }
    memcpy(t->s + t->len, s, (size_t)len);
    t->len += len;
    t->s[t->len] = 0;
}

void text_printf(struct text *t, const char *fmt, ...)
{
    char b[1000];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    text_add(t, b, -1);
}

void text_free(struct text *t)
{
    free(t->s);
    memset(t, 0, sizeof *t);
}
