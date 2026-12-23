#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "util.h"

const char *progname = "?";

static void vwarn(const char *fmt, va_list ap)
{
    fflush(stdout);
    fprintf(stderr, "%s: ", progname);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    fflush(stderr);
}

void warn(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vwarn(fmt, ap);
    va_end(ap);
}

void warn_errno(const char *what)
{
    int e = errno;
    warn("%s: %s", what, strerror(e));
    errno = e;
}

void die(int status, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vwarn(fmt, ap);
    va_end(ap);
    exit(status);
}

void usage(const char *text)
{
    fprintf(stderr, "usage: %s %s\n", progname, text);
    exit(2);
}

void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p)
        die(2, "out of memory");
    return p;
}

void *xrealloc(void *p, size_t n)
{
    p = realloc(p, n ? n : 1);
    if (!p)
        die(2, "out of memory");
    return p;
}

char *xstrndup(const char *s, size_t n)
{
    char *d = xmalloc(n + 1);
    memcpy(d, s, n);
    d[n] = 0;
    return d;
}

char *xstrdup(const char *s) { return xstrndup(s, strlen(s)); }

static void buf_reserve(struct buf *b, size_t more)
{
    if (b->n + more + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 64;
        while (cap < b->n + more + 1)
            cap *= 2;
        b->p = xrealloc(b->p, cap);
        b->cap = cap;
    }
}

void buf_add(struct buf *b, const void *s, size_t n)
{
    buf_reserve(b, n);
    if (n)
        memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

void buf_addc(struct buf *b, int c)
{
    buf_reserve(b, 1);
    b->p[b->n++] = (char)c;
    b->p[b->n] = 0;
}

void buf_puts(struct buf *b, const char *s) { buf_add(b, s, strlen(s)); }

char *buf_str(struct buf *b)
{
    if (!b->p)
        buf_add(b, "", 0);
    return b->p;
}

void buf_free(struct buf *b)
{
    free(b->p);
    b->p = NULL;
    b->n = b->cap = 0;
}

void vec_add(struct vec *v, char *s)
{
    if (v->n + 2 > v->cap) {
        v->cap = v->cap ? v->cap * 2 : 16;
        v->v = xrealloc(v->v, (size_t)v->cap * sizeof *v->v);
    }
    v->v[v->n++] = s;
    v->v[v->n] = NULL;
}

void vec_free(struct vec *v)
{
    int i;
    for (i = 0; i < v->n; i++)
        free(v->v[i]);
    free(v->v);
    v->v = NULL;
    v->n = v->cap = 0;
}

static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

void vec_sort(struct vec *v)
{
    if (v->n > 1)
        qsort(v->v, (size_t)v->n, sizeof *v->v, cmp_str);
}

int read_line(FILE *f, struct buf *b, int *nl)
{
    int c;

    b->n = 0;
    buf_add(b, "", 0);
    while ((c = getc(f)) != EOF && c != '\n')
        buf_addc(b, c);
    if (nl)
        *nl = c == '\n';
    return c == '\n' || b->n > 0;
}

int read_all(int fd, struct buf *b)
{
    char tmp[4096];
    for (;;) {
        ssize_t r = read(fd, tmp, sizeof tmp);
        if (r > 0)
            buf_add(b, tmp, (size_t)r);
        else if (r == 0)
            return 0;
        else if (errno != EINTR)
            return -1;
    }
}

int write_all(int fd, const void *p, size_t n)
{
    const char *s = p;
    while (n) {
        ssize_t w = write(fd, s, n);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        s += w;
        n -= (size_t)w;
    }
    return 0;
}

char *path_join(const char *dir, const char *name)
{
    size_t d = strlen(dir), n = strlen(name);
    char *p = xmalloc(d + n + 2);

    memcpy(p, dir, d);
    if (d && dir[d - 1] != '/')
        p[d++] = '/';
    memcpy(p + d, name, n + 1);
    return p;
}

const char *path_base(const char *path)
{
    const char *s = strrchr(path, '/');
    return s && s[1] ? s + 1 : path;
}

char *path_last(const char *path)
{
    size_t end = strlen(path), start;

    while (end > 1 && path[end - 1] == '/')
        end--;
    for (start = end; start && path[start - 1] != '/'; start--)
        ;
    return start == end ? xstrndup(path, end) : xstrndup(path + start, end - start);
}

FILE *open_input(const char *path)
{
    FILE *f;
    if (!strcmp(path, "-"))
        return stdin;
    f = fopen(path, "r");
    if (!f)
        warn_errno(path);
    return f;
}

void close_input(FILE *f)
{
    if (f == stdin)
        clearerr(f);
    else
        fclose(f);
}

int finish_output(int status)
{
    if (fflush(stdout) || ferror(stdout)) {
        warn("write error");
        return status ? status : 1;
    }
    return status;
}

int parse_count(const char *s, long *out)
{
    char *end;
    if (!*s)
        return 0;
    *out = strtol(s, &end, 10);
    return !*end;
}
