/* test and [ */
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "escape.h"
#include "util.h"

struct ctx {
    char **v;
    int n, pos, bad;
};

static int is_unary(const char *s)
{
    return s[0] == '-' && s[1] && !s[2] && strchr("bcdefghLnprsStuwxz", s[1]);
}

static int is_binary(const char *s)
{
    static const char *const ops[] = { "=", "==", "!=", "-eq", "-ne", "-gt", "-ge", "-lt", "-le",
                                       "-nt", "-ot", "-ef", "<", ">" };
    size_t i;
    for (i = 0; i < sizeof ops / sizeof *ops; i++)
        if (!strcmp(s, ops[i]))
            return 1;
    return 0;
}

static long long integer(struct ctx *c, const char *s)
{
    char *end;
    long long v = strtoll(s, &end, 10);
    while (*end == ' ' || *end == '\t')
        end++;
    if (*end || end == s) {
        warn("test: %s: integer expected", s);
        c->bad = 1;
    }
    return v;
}

static int unary(struct ctx *c, int op, const char *a)
{
    struct stat st;

    switch (op) {
    case 'n': return *a != 0;
    case 'z': return !*a;
    case 't': return isatty((int)integer(c, a));
    default: break;
    }
    if (stat(a, &st))
        return 0;
    switch (op) {
    case 'b': return S_ISBLK(st.st_mode);
    case 'c': return S_ISCHR(st.st_mode);
    case 'd': return S_ISDIR(st.st_mode);
    case 'e': return 1;
    case 'f': return S_ISREG(st.st_mode);
    case 'p': return S_ISFIFO(st.st_mode);
    case 's': return st.st_size > 0;
    case 'S': return S_ISSOCK(st.st_mode);
    case 'r': return (st.st_mode & 0444) != 0;
    case 'w': return (st.st_mode & 0222) != 0;
    case 'x': return (st.st_mode & 0111) != 0;
    default: return 0;          /* set-id, sticky and links do not exist */
    }
}

static int binary(struct ctx *c, const char *a, const char *op, const char *b)
{
    struct stat sa, sb;

    if (!strcmp(op, "=") || !strcmp(op, "=="))
        return !strcmp(a, b);
    if (!strcmp(op, "!="))
        return strcmp(a, b) != 0;
    if (!strcmp(op, "<"))
        return strcmp(a, b) < 0;
    if (!strcmp(op, ">"))
        return strcmp(a, b) > 0;
    if (!strcmp(op, "-nt") || !strcmp(op, "-ot")) {
        int ha = !stat(a, &sa), hb = !stat(b, &sb);
        if (op[1] == 'n')
            return ha && (!hb || sa.st_mtime > sb.st_mtime);
        return hb && (!ha || sa.st_mtime < sb.st_mtime);
    }
    if (!strcmp(op, "-ef"))
        return !stat(a, &sa) && !stat(b, &sb) && sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
    {
        long long x = integer(c, a), y = integer(c, b);
        switch (op[1] * 256 + op[2]) {
        case 'e' * 256 + 'q': return x == y;
        case 'n' * 256 + 'e': return x != y;
        case 'g' * 256 + 't': return x > y;
        case 'g' * 256 + 'e': return x >= y;
        case 'l' * 256 + 't': return x < y;
        default: return x <= y;
        }
    }
}

static int or_expr(struct ctx *c);

static int primary(struct ctx *c)
{
    const char *a;
    int r;

    if (c->pos >= c->n) {
        c->bad = 1;
        return 0;
    }
    a = c->v[c->pos];
    if (c->n - c->pos >= 3 && is_binary(c->v[c->pos + 1])) {
        r = binary(c, a, c->v[c->pos + 1], c->v[c->pos + 2]);
        c->pos += 3;
        return r;
    }
    if (!strcmp(a, "(") && c->n - c->pos > 1) {
        c->pos++;
        r = or_expr(c);
        if (c->pos >= c->n || strcmp(c->v[c->pos], ")"))
            c->bad = 1;
        else
            c->pos++;
        return r;
    }
    if (is_unary(a) && c->n - c->pos >= 2) {
        r = unary(c, a[1], c->v[c->pos + 1]);
        c->pos += 2;
        return r;
    }
    c->pos++;
    return *a != 0;
}

static int not_expr(struct ctx *c)
{
    if (c->pos < c->n - 1 && !strcmp(c->v[c->pos], "!") &&
        !(c->n - c->pos >= 3 && is_binary(c->v[c->pos + 1]))) {
        c->pos++;
        return !not_expr(c);
    }
    return primary(c);
}

static int and_expr(struct ctx *c)
{
    int r = not_expr(c);
    while (c->pos < c->n && !strcmp(c->v[c->pos], "-a")) {
        c->pos++;
        r &= not_expr(c);
    }
    return r;
}

static int or_expr(struct ctx *c)
{
    int r = and_expr(c);
    while (c->pos < c->n && !strcmp(c->v[c->pos], "-o")) {
        c->pos++;
        r |= and_expr(c);
    }
    return r;
}

int do_test(int argc, char **argv)
{
    struct ctx c;
    int r;

    if (!strcmp(path_base(argv[0]), "[")) {
        if (argc < 2 || strcmp(argv[argc - 1], "]")) {
            warn("[: missing ]");
            return 2;
        }
        argc--;
    }
    c.v = argv + 1;
    c.n = argc - 1;
    c.pos = 0;
    c.bad = 0;
    if (!c.n)
        return 1;
    r = or_expr(&c);
    if (c.pos != c.n) {
        warn("test: syntax error");
        return 2;
    }
    if (c.bad)
        return 2;
    return !r;
}
