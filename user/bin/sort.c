/* sort [-bfnrsu] [-o file] [-t char] [-k f[.c][bfnr][,f[.c][bfnr]]] [file...] */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

struct key {
    long sfield, schar, efield, echar;   /* 1-based; efield 0: end of line */
    int num, rev, fold, blanks, eblanks;
};

static struct key keys[16], global;
static int nkeys, sep, stable, unique;

struct line {
    char *s;
    size_t n, order;
};

static int blank(int c) { return c == ' ' || c == '\t'; }

/* The start of field f (1-based). */
static const char *field_start(const char *p, long f)
{
    for (; f > 1 && *p; f--) {
        if (sep) {
            while (*p && *p != sep)
                p++;
            if (*p)
                p++;
        } else {
            while (blank((unsigned char)*p))
                p++;
            while (*p && !blank((unsigned char)*p))
                p++;
        }
    }
    return p;
}

static void key_span(const struct line *l, const struct key *k, const char **a, const char **b)
{
    const char *end = l->s + l->n, *s, *e = end;
    long c;

    s = field_start(l->s, k->sfield);
    if (k->blanks)
        while (blank((unsigned char)*s))
            s++;
    for (c = k->schar; c > 1 && s < end; c--)
        s++;
    if (k->efield) {
        e = field_start(l->s, k->efield);
        if (k->echar) {
            if (k->eblanks)
                while (blank((unsigned char)*e))
                    e++;
            for (c = k->echar; c > 0 && e < end; c--)
                e++;
        } else if (sep) {
            while (*e && *e != sep)
                e++;
        } else {
            while (blank((unsigned char)*e))
                e++;
            while (*e && !blank((unsigned char)*e))
                e++;
        }
    }
    *a = s;
    *b = e < s ? s : e;
}

/* Compares two decimal numbers without converting them. */
static int numeric(const char *a, const char *ae, const char *b, const char *be)
{
    const char *p[2], *e[2], *ip[2], *fp[2];
    int neg[2], zero[2], i, r = 0;
    size_t il[2], fl[2], k;

    p[0] = a, e[0] = ae, p[1] = b, e[1] = be;
    for (i = 0; i < 2; i++) {
        const char *q = p[i];
        while (q < e[i] && blank((unsigned char)*q))
            q++;
        neg[i] = q < e[i] && *q == '-';
        if (neg[i])
            q++;
        while (q < e[i] && *q == '0')
            q++;
        ip[i] = q;
        while (q < e[i] && isdigit((unsigned char)*q))
            q++;
        il[i] = (size_t)(q - ip[i]);
        fp[i] = q;
        fl[i] = 0;
        if (q < e[i] && *q == '.') {
            fp[i] = ++q;
            while (q < e[i] && isdigit((unsigned char)*q))
                q++;
            fl[i] = (size_t)(q - fp[i]);
            while (fl[i] && fp[i][fl[i] - 1] == '0')
                fl[i]--;
        }
        zero[i] = !il[i] && !fl[i];
        if (zero[i])
            neg[i] = 0;
    }
    if (neg[0] != neg[1])
        return neg[0] ? -1 : 1;
    if (il[0] != il[1])
        r = il[0] < il[1] ? -1 : 1;
    else
        r = memcmp(ip[0], ip[1], il[0]);
    if (!r) {
        k = fl[0] < fl[1] ? fl[0] : fl[1];
        r = memcmp(fp[0], fp[1], k);
        if (!r && fl[0] != fl[1])
            r = fl[0] < fl[1] ? -1 : 1;
    }
    return neg[0] ? -r : r;
}

static int compare_key(const struct line *x, const struct line *y, const struct key *k)
{
    const char *a, *ae, *b, *be;
    int r = 0;

    key_span(x, k, &a, &ae);
    key_span(y, k, &b, &be);
    if (k->num) {
        r = numeric(a, ae, b, be);
    } else {
        while (a < ae && b < be && !r) {
            int c = (unsigned char)*a++, d = (unsigned char)*b++;
            if (k->fold) {
                c = toupper(c);
                d = toupper(d);
            }
            r = c - d;
        }
        if (!r)
            r = (a < ae) - (b < be);
    }
    return k->rev ? -r : r;
}

static int compare_keys(const struct line *x, const struct line *y)
{
    int i, r;
    for (i = 0; i < nkeys; i++) {
        r = compare_key(x, y, &keys[i]);
        if (r)
            return r;
    }
    return 0;
}

static int compare(const void *a, const void *b)
{
    const struct line *x = a, *y = b;
    int r = compare_keys(x, y);

    if (r)
        return r;
    if (!stable && !unique) {       /* last resort: the whole line */
        size_t n = x->n < y->n ? x->n : y->n;
        r = memcmp(x->s, y->s, n);
        if (!r && x->n != y->n)
            r = x->n < y->n ? -1 : 1;
        if (r)
            return global.rev ? -r : r;
    }
    return x->order < y->order ? -1 : x->order > y->order;
}

static int modifier(struct key *k, int c, int end)
{
    switch (c) {
    case 'b':
        if (end)
            k->eblanks = 1;
        else
            k->blanks = 1;
        return 1;
    case 'f': k->fold = 1; return 1;
    case 'n': k->num = 1; return 1;
    case 'r': k->rev = 1; return 1;
    default: return 0;
    }
}

static const char *position(const char *s, struct key *k, long *f, long *c, int end)
{
    char *p;
    *f = strtol(s, &p, 10);
    if (p == s || *f < 1)
        usage("-k field[.char][bfnr][,field[.char][bfnr]]");
    if (*p == '.')
        *c = strtol(p + 1, &p, 10);
    while (modifier(k, *p, end))
        p++;
    return p;
}

int main(int argc, char **argv)
{
    int i = 1, status = 0, nk = 0;
    const char *output = NULL, *specs[16];
    struct line *v = NULL;
    size_t n = 0, cap = 0, k;
    struct buf b = { NULL, 0, 0 };
    FILE *out = stdout;

    progname = "sort";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o;
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (o = argv[i] + 1; *o; o++) {
            if (modifier(&global, *o, 0))
                continue;
            if (*o == 's') {
                stable = 1;
            } else if (*o == 'u') {
                unique = 1;
            } else if (*o == 'o' || *o == 't' || *o == 'k') {
                const char *arg = o[1] ? o + 1 : (i + 1 < argc ? argv[++i] : NULL);
                if (!arg)
                    usage("[-bfnrsu] [-o file] [-t char] [-k key] [file...]");
                if (*o == 'o')
                    output = arg;
                else if (*o == 't')
                    sep = (unsigned char)*arg;
                else if (nk < 16)
                    specs[nk++] = arg;
                break;
            } else {
                usage("[-bfnrsu] [-o file] [-t char] [-k key] [file...]");
            }
        }
    }
    global.eblanks = global.blanks;
    for (nkeys = 0; nkeys < nk; nkeys++) {
        struct key *key = &keys[nkeys];
        const char *p;
        key->schar = 1;
        p = position(specs[nkeys], key, &key->sfield, &key->schar, 0);
        if (*p == ',')
            p = position(p + 1, key, &key->efield, &key->echar, 1);
        if (*p)
            usage("-k field[.char][bfnr][,field[.char][bfnr]]");
        if (!key->num && !key->rev && !key->fold && !key->blanks && !key->eblanks) {
            key->num = global.num;
            key->rev = global.rev;
            key->fold = global.fold;
            key->blanks = key->eblanks = global.blanks;
        }
    }
    if (!nkeys) {
        keys[0] = global;
        keys[0].sfield = keys[0].schar = 1;
        nkeys = 1;
    }
    do {
        FILE *f = open_input(i < argc ? argv[i] : "-");
        if (!f) {
            status = 2;
            continue;
        }
        while (read_line(f, &b, NULL)) {
            if (n == cap) {
                cap = cap ? cap * 2 : 256;
                v = xrealloc(v, cap * sizeof *v);
            }
            v[n].s = xstrndup(b.p, b.n);
            v[n].n = b.n;
            v[n].order = n;
            n++;
        }
        close_input(f);
    } while (++i < argc);
    if (status)
        return status;
    if (n > 1)
        qsort(v, n, sizeof *v, compare);
    if (output && !(out = fopen(output, "w"))) {
        warn_errno(output);
        return 2;
    }
    for (k = 0; k < n; k++) {
        if (unique && k && !compare_keys(&v[k - 1], &v[k]))
            continue;
        fwrite(v[k].s, 1, v[k].n, out);
        putc('\n', out);
    }
    if (out != stdout && fclose(out)) {
        warn_errno(output);
        return 2;
    }
    return finish_output(0);
}
