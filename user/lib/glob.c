#include <ctype.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "glob.h"

static int in_class(const char *name, size_t n, int c)
{
    static const char *const names[] = { "alnum", "alpha", "blank", "cntrl", "digit", "graph",
                                         "lower", "print", "punct", "space", "upper", "xdigit" };
    int i;
    for (i = 0; i < 12; i++)
        if (strlen(names[i]) == n && !memcmp(names[i], name, n))
            break;
    switch (i) {
    case 0: return isalnum(c) != 0;
    case 1: return isalpha(c) != 0;
    case 2: return c == ' ' || c == '\t';
    case 3: return iscntrl(c) != 0;
    case 4: return isdigit(c) != 0;
    case 5: return isgraph(c) != 0;
    case 6: return islower(c) != 0;
    case 7: return isprint(c) != 0;
    case 8: return ispunct(c) != 0;
    case 9: return isspace(c) != 0;
    case 10: return isupper(c) != 0;
    case 11: return isxdigit(c) != 0;
    default: return 0;
    }
}

/* p points after '['. Returns the end of the bracket expression, or NULL if it
 * is not one; *hit says whether c is in it. */
static const char *bracket(const char *p, int c, int *hit)
{
    int negate = 0, first = 1, found = 0;

    if (*p == '!' || *p == '^') {
        negate = 1;
        p++;
    }
    for (;; first = 0) {
        int lo, hi;
        if (!*p)
            return NULL;
        if (*p == ']' && !first)
            break;
        if (p[0] == '[' && p[1] == ':') {
            const char *q = strstr(p + 2, ":]");
            if (q) {
                if (in_class(p + 2, (size_t)(q - p - 2), c))
                    found = 1;
                p = q + 2;
                continue;
            }
        }
        if (*p == '\\' && p[1])
            p++;
        lo = hi = (unsigned char)*p++;
        if (*p == '-' && p[1] && p[1] != ']') {
            p++;
            if (*p == '\\' && p[1])
                p++;
            hi = (unsigned char)*p++;
        }
        if (c >= lo && c <= hi)
            found = 1;
    }
    *hit = found != negate;
    return p + 1;
}

int pat_match(const char *p, const char *s, int flags)
{
    const char *star_p = NULL, *star_s = NULL, *start = s;

    if ((flags & PM_PERIOD) && *s == '.' && !(*p == '.' || (p[0] == '\\' && p[1] == '.')))
        return 0;
    for (;;) {
        int c = (unsigned char)*s, ok = 0;
        const char *np = p;

        if (*p == '*') {
            star_p = ++p;
            star_s = s;
            continue;
        }
        if (!c)
            return !*p;
        if (*p == '?') {
            ok = !((flags & PM_PATHNAME) && c == '/');
            np = p + 1;
        } else if (*p == '[') {
            int hit = 0;
            np = bracket(p + 1, c, &hit);
            if (np) {
                ok = hit && !((flags & PM_PATHNAME) && c == '/');
            } else {
                ok = c == '[';
                np = p + 1;
            }
        } else if (*p == '\\' && p[1]) {
            ok = c == (unsigned char)p[1];
            np = p + 2;
        } else if (*p) {
            ok = c == (unsigned char)*p;
            np = p + 1;
        }
        if (ok) {
            p = np;
            s++;
            continue;
        }
        /* let the last star swallow one more character */
        if (!star_p || !*star_s || ((flags & PM_PATHNAME) && *star_s == '/') || star_s < start)
            return 0;
        s = ++star_s;
        p = star_p;
    }
}

int pat_has_magic(const char *p)
{
    for (; *p; p++) {
        if (*p == '\\' && p[1])
            p++;
        else if (*p == '*' || *p == '?')
            return 1;
        else if (*p == '[' && strchr(p + 1, ']'))
            return 1;
    }
    return 0;
}

void pat_unescape(char *s)
{
    char *d = s;
    for (; *s; s++) {
        if (*s == '\\' && s[1])
            s++;
        *d++ = *s;
    }
    *d = 0;
}

/* prefix is a literal path ending in '/' (or empty); rest is the pattern. */
static void walk(const char *prefix, const char *rest, struct vec *out)
{
    const char *slash = strchr(rest, '/');
    size_t clen = slash ? (size_t)(slash - rest) : strlen(rest);
    char *comp = xstrndup(rest, clen);
    struct buf path = { NULL, 0, 0 };
    struct stat st;

    buf_puts(&path, prefix);
    if (!pat_has_magic(comp)) {
        pat_unescape(comp);
        buf_puts(&path, comp);
        if (slash) {
            buf_addc(&path, '/');
            walk(buf_str(&path), slash + 1, out);
        } else if ((*comp || *prefix) && stat(buf_str(&path), &st) == 0) {
            vec_add(out, xstrdup(buf_str(&path)));
        }
    } else {
        DIR *d = opendir(*prefix ? prefix : ".");
        struct vec names = { NULL, 0, 0 };
        struct dirent *e;
        int i;

        if (d) {
            while ((e = readdir(d)) != NULL)
                if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..") &&
                    pat_match(comp, e->d_name, PM_PERIOD))
                    vec_add(&names, xstrdup(e->d_name));
            closedir(d);
        }
        vec_sort(&names);
        for (i = 0; i < names.n; i++) {
            path.n = 0;
            buf_puts(&path, prefix);
            buf_puts(&path, names.v[i]);
            if (slash) {
                if (stat(buf_str(&path), &st) == 0 && S_ISDIR(st.st_mode)) {
                    buf_addc(&path, '/');
                    walk(buf_str(&path), slash + 1, out);
                }
            } else {
                vec_add(out, xstrdup(buf_str(&path)));
            }
        }
        vec_free(&names);
    }
    buf_free(&path);
    free(comp);
}

int glob_expand(const char *pattern, struct vec *out)
{
    int before = out->n;
    if (*pattern == '/')
        walk("/", pattern + 1, out);
    else
        walk("", pattern, out);
    return out->n - before;
}
