/* The scanf engine. */
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include <limits.h>
#include "format.h"

#define NUMBUF 128      /* longer numbers go to the heap */

enum { L_NONE, L_HH, L_H, L_L, L_LL, L_J, L_Z, L_T, L_BIGL };

struct reader {
    struct __source *src;
    int count;              /* characters consumed */
};

static int rd(struct reader *r)
{
    int c = r->src->get(r->src);
    if (c >= 0)
        r->count++;
    return c;
}

static void unrd(struct reader *r, int c)
{
    if (c >= 0) {
        r->src->unget(r->src, c);
        r->count--;
    }
}

static void skip_space(struct reader *r)
{
    int c;
    do {
        c = rd(r);
    } while (c >= 0 && isspace(c));
    unrd(r, c);
}

/* A field being collected: characters are accepted while the field has width. */
struct field {
    struct reader *r;
    char small[NUMBUF];
    char *buf;      /* small, or from malloc */
    int len, cap;
    int left;       /* remaining width */
    int c;          /* lookahead, not yet consumed by the field */
};

static void advance(struct field *f)
{
    if (f->len == f->cap - 1 && f->cap <= INT_MAX / 2) {
        char *p = malloc((size_t)f->cap * 2);
        if (p) {
            memcpy(p, f->buf, (size_t)f->len);
            if (f->buf != f->small)
                free(f->buf);
            f->buf = p;
            f->cap *= 2;
        }
    }
    if (f->len < f->cap - 1)
        f->buf[f->len++] = (char)f->c;
    f->c = --f->left > 0 ? rd(f->r) : -1;
}

static int accept_ci(struct field *f, int lower)
{
    if (f->c >= 0 && tolower(f->c) == lower) {
        advance(f);
        return 1;
    }
    return 0;
}

static void accept_sign(struct field *f)
{
    if (f->c == '+' || f->c == '-')
        advance(f);
}

static int is_digit_in(int c, int base)
{
    if (c < 0)
        return 0;
    if (base == 16)
        return isxdigit(c);
    return c >= '0' && c < '0' + base;
}

/* Returns 1 if the field is a complete integer. */
static int collect_int(struct field *f, int base, int *basep)
{
    int digits = 0;

    accept_sign(f);
    if ((base == 0 || base == 16) && f->c == '0') {
        advance(f);
        digits = 1;
        if (accept_ci(f, 'x')) {
            base = 16;
            digits = 0;
        } else if (base == 0) {
            base = 8;
        }
    }
    if (base == 0)
        base = 10;
    while (is_digit_in(f->c, base)) {
        advance(f);
        digits = 1;
    }
    *basep = base;
    return digits;
}

static int collect_word(struct field *f, const char *w)
{
    for (; *w; w++)
        if (!accept_ci(f, *w))
            return 0;
    return 1;
}

static int collect_float(struct field *f)
{
    int digits = 0, base = 10, mark = 'e';

    accept_sign(f);
    if (f->c >= 0 && tolower(f->c) == 'i') {
        if (!collect_word(f, "inf"))
            return 0;
        if (f->c >= 0 && tolower(f->c) == 'i')
            return collect_word(f, "inity");
        return 1;
    }
    if (f->c >= 0 && tolower(f->c) == 'n') {
        if (!collect_word(f, "nan"))
            return 0;
        if (!accept_ci(f, '('))
            return 1;
        while (f->c >= 0 && (isalnum(f->c) || f->c == '_'))
            advance(f);
        return accept_ci(f, ')');
    }
    if (f->c == '0') {
        advance(f);
        digits = 1;
        if (accept_ci(f, 'x')) {
            base = 16;
            mark = 'p';
            digits = 0;
        }
    }
    while (is_digit_in(f->c, base)) {
        advance(f);
        digits = 1;
    }
    if (accept_ci(f, '.'))
        while (is_digit_in(f->c, base)) {
            advance(f);
            digits = 1;
        }
    if (!digits)
        return 0;
    if (accept_ci(f, mark)) {
        accept_sign(f);
        if (!is_digit_in(f->c, 10))
            return 0;
        while (is_digit_in(f->c, 10))
            advance(f);
    }
    return 1;
}

static void store_int(va_list *ap, int len, unsigned long long v)
{
    switch (len) {
    case L_HH: *va_arg(*ap, unsigned char *) = (unsigned char)v; break;
    case L_H: *va_arg(*ap, unsigned short *) = (unsigned short)v; break;
    case L_L: *va_arg(*ap, unsigned long *) = (unsigned long)v; break;
    case L_LL: case L_J: *va_arg(*ap, unsigned long long *) = v; break;
    case L_Z: case L_T: *va_arg(*ap, size_t *) = (size_t)v; break;
    default: *va_arg(*ap, unsigned *) = (unsigned)v; break;
    }
}

/* Parse a %[...] set starting after '['; returns a pointer past ']'. */
static const char *parse_set(const char *p, unsigned char set[256])
{
    int invert = 0, i, first = 1;

    memset(set, 0, 256);
    if (*p == '^') {
        invert = 1;
        p++;
    }
    for (; *p && (*p != ']' || first); p++, first = 0) {
        unsigned char lo = (unsigned char)*p;
        if (p[1] == '-' && p[2] && p[2] != ']') {
            for (i = lo; i <= (unsigned char)p[2]; i++)
                set[i] = 1;
            p += 2;
        } else {
            set[lo] = 1;
        }
    }
    if (invert)
        for (i = 0; i < 256; i++)
            set[i] = !set[i];
    return *p ? p + 1 : p;
}

int __vscan(struct __source *src, const char *fmt, va_list args)
{
    struct reader r;
    va_list ap;
    int assigned = 0, converted = 0;
    int no_input = 0;       /* input failure, as opposed to matching failure */

    r.src = src;
    r.count = 0;
    va_copy(ap, args);
    while (*fmt) {
        int suppress = 0, width = 0, len = L_NONE, c;
        char conv;

        if (isspace((unsigned char)*fmt)) {
            while (isspace((unsigned char)*fmt))
                fmt++;
            skip_space(&r);
            continue;
        }
        if (*fmt != '%') {
            c = rd(&r);
            if (c != (unsigned char)*fmt) {
                no_input = c < 0;
                unrd(&r, c);
                goto fail;
            }
            fmt++;
            continue;
        }
        fmt++;
        if (*fmt == '*') {
            suppress = 1;
            fmt++;
        }
        while (isdigit((unsigned char)*fmt))
            width = width < 100000000 ? width * 10 + (*fmt++ - '0') : (fmt++, width);
        switch (*fmt) {
        case 'h':
            len = L_H;
            if (*++fmt == 'h') {
                len = L_HH;
                fmt++;
            }
            break;
        case 'l':
            len = L_L;
            if (*++fmt == 'l') {
                len = L_LL;
                fmt++;
            }
            break;
        case 'j': len = L_J; fmt++; break;
        case 'z': len = L_Z; fmt++; break;
        case 't': len = L_T; fmt++; break;
        case 'L': len = L_BIGL; fmt++; break;
        default: break;
        }
        conv = *fmt;
        if (!conv)
            break;
        fmt++;

        if (conv == 'n') {
            if (!suppress)
                store_int(&ap, len, (unsigned long long)r.count);
            continue;
        }
        if (conv != 'c' && conv != '[')
            skip_space(&r);

        if (conv == '%') {
            c = rd(&r);
            if (c != '%') {
                no_input = c < 0;
                unrd(&r, c);
                goto fail;
            }
            continue;
        }
        if (conv == 'c') {
            char *out = suppress ? NULL : va_arg(ap, char *);
            int n = width ? width : 1, i;
            for (i = 0; i < n; i++) {
                c = rd(&r);
                if (c < 0) {
                    no_input = !i;
                    goto fail;
                }
                if (out)
                    out[i] = (char)c;
            }
        } else if (conv == 's' || conv == '[') {
            unsigned char set[256];
            char *out;
            int n = 0, left = width ? width : INT_MAX;
            if (conv == '[') {
                fmt = parse_set(fmt, set);
            } else {
                int i;
                for (i = 0; i < 256; i++)
                    set[i] = !isspace(i);
            }
            out = suppress ? NULL : va_arg(ap, char *);
            while (left-- > 0) {
                c = rd(&r);
                if (c < 0 || !set[c]) {
                    no_input = !n && c < 0;
                    unrd(&r, c);
                    break;
                }
                if (out)
                    out[n] = (char)c;
                n++;
            }
            if (!n)
                goto fail;
            if (out)
                out[n] = 0;
        } else {
            struct field f;
            int base = 0, ok;

            f.r = &r;
            f.buf = f.small;
            f.len = 0;
            f.cap = NUMBUF;
            f.left = width ? width : INT_MAX;
            f.c = rd(&r);
            if (f.c < 0) {
                no_input = 1;
                goto fail;
            }
            switch (conv) {
            case 'd': ok = collect_int(&f, 10, &base); break;
            case 'i': ok = collect_int(&f, 0, &base); break;
            case 'u': ok = collect_int(&f, 10, &base); break;
            case 'o': ok = collect_int(&f, 8, &base); break;
            case 'x': case 'X': ok = collect_int(&f, 16, &base); break;
            case 'p':       /* printf writes a null pointer as "(nil)" */
                ok = f.c == '(' ? collect_word(&f, "(nil)") : collect_int(&f, 16, &base);
                break;
            case 'a': case 'A': case 'e': case 'E':
            case 'f': case 'F': case 'g': case 'G': ok = collect_float(&f); break;
            default:
                unrd(&r, f.c);
                goto fail;
            }
            unrd(&r, f.c);
            if (!ok) {
                if (f.buf != f.small)
                    free(f.buf);
                goto fail;
            }
            f.buf[f.len] = 0;
            if (conv == 'd' || conv == 'i') {
                long long v = strtoll(f.buf, NULL, base);
                if (!suppress)
                    store_int(&ap, len, (unsigned long long)v);
            } else if (conv == 'u' || conv == 'o' || conv == 'x' || conv == 'X') {
                unsigned long long v = strtoull(f.buf, NULL, base);
                if (!suppress)
                    store_int(&ap, len, v);
            } else if (conv == 'p') {
                unsigned long long v = strtoull(f.buf, NULL, 16);
                if (!suppress)
                    *va_arg(ap, void **) = (void *)(uintptr_t)v;
            } else if (!suppress) {
                if (len == L_L || len == L_BIGL) {
                    double v = strtod(f.buf, NULL);
                    memcpy(va_arg(ap, double *), &v, sizeof v);
                } else {
                    float v = strtof(f.buf, NULL);
                    memcpy(va_arg(ap, float *), &v, sizeof v);
                }
            }
            if (f.buf != f.small)
                free(f.buf);
        }
        converted = 1;
        if (!suppress)
            assigned++;
    }
    va_end(ap);
    return assigned;
fail:
    va_end(ap);
    /* EOF only for an input failure before the first conversion completed */
    return (no_input && !converted) ? -1 : assigned;
}
