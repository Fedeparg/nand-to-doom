/* diff [-qu] [-U n] [-r] file1 file2 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "fsutil.h"
#include "lcs.h"
#include "util.h"

struct text {
    char **line;
    size_t *len;
    int n, cap;
    int no_newline;
    int *id;
    char *changed;
};

static int unified, context = 3, quiet, recursive;

static int load(const char *name, struct text *t)
{
    FILE *f = open_input(name);
    struct buf b = { NULL, 0, 0 };
    int nl = 1;

    if (!f)
        return -1;
    memset(t, 0, sizeof *t);
    while (read_line(f, &b, &nl)) {
        if (t->n == t->cap) {
            t->cap = t->cap ? t->cap * 2 : 64;
            t->line = xrealloc(t->line, (size_t)t->cap * sizeof *t->line);
            t->len = xrealloc(t->len, (size_t)t->cap * sizeof *t->len);
        }
        t->line[t->n] = xstrndup(b.p, b.n);
        t->len[t->n] = b.n;
        t->n++;
        if (!nl)
            t->no_newline = 1;
    }
    close_input(f);
    buf_free(&b);
    return 0;
}

struct ref {
    const struct text *t;
    int i;
};

static int cmp_ref(const void *a, const void *b)
{
    const struct ref *x = a, *y = b;
    size_t nx = x->t->len[x->i], ny = y->t->len[y->i];
    int r = memcmp(x->t->line[x->i], y->t->line[y->i], nx < ny ? nx : ny);
    int ex = x->t->no_newline && x->i == x->t->n - 1, ey = y->t->no_newline && y->i == y->t->n - 1;

    if (r)
        return r;
    if (nx != ny)
        return nx < ny ? -1 : 1;
    return ex - ey;         /* a missing newline makes the line differ */
}

/* Gives equal lines equal numbers. */
static void identify(struct text *a, struct text *b)
{
    int total = a->n + b->n, i, id = 0;
    struct ref *v = xmalloc((size_t)total * sizeof *v);

    a->id = xmalloc((size_t)a->n * sizeof *a->id);
    b->id = xmalloc((size_t)b->n * sizeof *b->id);
    a->changed = xmalloc((size_t)a->n);
    b->changed = xmalloc((size_t)b->n);
    for (i = 0; i < total; i++) {
        v[i].t = i < a->n ? a : b;
        v[i].i = i < a->n ? i : i - a->n;
    }
    qsort(v, (size_t)total, sizeof *v, cmp_ref);
    for (i = 0; i < total; i++) {
        if (i && cmp_ref(&v[i - 1], &v[i]))
            id++;
        (v[i].t == a ? a->id : b->id)[v[i].i] = id;
    }
    free(v);
}

static void put(const char *prefix, const struct text *t, int i)
{
    printf("%s", prefix);
    fwrite(t->line[i], 1, t->len[i], stdout);
    putchar('\n');
    if (t->no_newline && i == t->n - 1)
        puts("\\ No newline at end of file");
}

struct hunk { int a0, a1, b0, b1; };    /* changed ranges, half open */

static void range(int from, int to)
{
    if (to - from <= 1)
        printf("%d", to);
    else
        printf("%d,%d", from + 1, to);
}

static void print_normal(const struct text *a, const struct text *b, const struct hunk *h, int n)
{
    int k, i;
    for (k = 0; k < n; k++, h++) {
        range(h->a0, h->a1);
        putchar(h->a0 == h->a1 ? 'a' : h->b0 == h->b1 ? 'd' : 'c');
        range(h->b0, h->b1);
        putchar('\n');
        for (i = h->a0; i < h->a1; i++)
            put("< ", a, i);
        if (h->a0 != h->a1 && h->b0 != h->b1)
            puts("---");
        for (i = h->b0; i < h->b1; i++)
            put("> ", b, i);
    }
}

static void unified_range(int from, int to)
{
    if (to - from == 1)
        printf("%d", to);
    else
        printf("%d,%d", to > from ? from + 1 : from, to - from);
}

static void print_unified(const struct text *a, const struct text *b, const struct hunk *h, int n,
                          const char *na, const char *nb)
{
    int k = 0;

    printf("--- %s\n+++ %s\n", na, nb);
    while (k < n) {
        int last = k, a0, a1, b0, b1, i, j;
        while (last + 1 < n && h[last + 1].a0 - h[last].a1 <= 2 * context)
            last++;
        a0 = h[k].a0 > context ? h[k].a0 - context : 0;
        b0 = h[k].b0 - (h[k].a0 - a0);
        a1 = h[last].a1 + context < a->n ? h[last].a1 + context : a->n;
        b1 = h[last].b1 + (a1 - h[last].a1);
        printf("@@ -");
        unified_range(a0, a1);
        printf(" +");
        unified_range(b0, b1);
        printf(" @@\n");
        i = a0;
        for (; k <= last; k++) {
            while (i < h[k].a0)
                put(" ", a, i++);
            while (i < h[k].a1)
                put("-", a, i++);
            for (j = h[k].b0; j < h[k].b1; j++)
                put("+", b, j);
        }
        while (i < a1)
            put(" ", a, i++);
    }
}

static int diff_files(const char *na, const char *nb, const char *header)
{
    struct text a, b;
    struct hunk *h;
    int i = 0, j = 0, n = 0;

    if (load(na, &a) || load(nb, &b))
        return 2;
    identify(&a, &b);
    lcs_diff(a.id, a.n, b.id, b.n, a.changed, b.changed);
    h = xmalloc((size_t)(a.n + b.n + 1) * sizeof *h);
    while (i < a.n || j < b.n) {
        if ((i < a.n && a.changed[i]) || (j < b.n && b.changed[j])) {
            h[n].a0 = i;
            h[n].b0 = j;
            while (i < a.n && a.changed[i])
                i++;
            while (j < b.n && b.changed[j])
                j++;
            h[n].a1 = i;
            h[n].b1 = j;
            n++;
        } else {
            i++;
            j++;
        }
    }
    if (n) {
        if (quiet) {
            printf("Files %s and %s differ\n", na, nb);
        } else {
            if (header)
                puts(header);
            if (unified)
                print_unified(&a, &b, h, n, na, nb);
            else
                print_normal(&a, &b, h, n);
        }
    }
    free(h);
    return n != 0;
}

static int diff_paths(const char *na, const char *nb, int depth)
{
    struct stat sa, sb;
    int da = strcmp(na, "-") && !stat(na, &sa) && S_ISDIR(sa.st_mode);
    int db = strcmp(nb, "-") && !stat(nb, &sb) && S_ISDIR(sb.st_mode);
    int status = 0, r;

    if (da && db) {
        struct vec va = { NULL, 0, 0 }, vb = { NULL, 0, 0 };
        int i = 0, j = 0;
        if (list_names(na, &va) || list_names(nb, &vb)) {
            warn_errno(na);
            return 2;
        }
        while (i < va.n || j < vb.n) {
            int c = i >= va.n ? 1 : j >= vb.n ? -1 : strcmp(va.v[i], vb.v[j]);
            if (c) {
                printf("Only in %s: %s\n", c < 0 ? na : nb, c < 0 ? va.v[i] : vb.v[j]);
                r = 1;
                if (c < 0)
                    i++;
                else
                    j++;
            } else {
                char *pa = path_join(na, va.v[i]), *pb = path_join(nb, vb.v[j]);
                struct stat s;
                if (!recursive && !stat(pa, &s) && S_ISDIR(s.st_mode)) {
                    printf("Common subdirectories: %s and %s\n", pa, pb);
                    r = 0;
                } else {
                    r = diff_paths(pa, pb, depth + 1);
                }
                free(pa);
                free(pb);
                i++;
                j++;
            }
            if (r > status)
                status = r;
        }
        return status;
    }
    if (da || db) {
        const char *dir = da ? na : nb, *file = da ? nb : na;
        char *p = path_join(dir, path_base(file));
        r = da ? diff_files(p, nb, NULL) : diff_files(na, p, NULL);
        free(p);
        return r;
    }
    if (depth) {
        struct buf h = { NULL, 0, 0 };
        buf_puts(&h, "diff ");
        if (unified)
            buf_puts(&h, "-u ");
        if (recursive)
            buf_puts(&h, "-r ");
        buf_puts(&h, na);
        buf_addc(&h, ' ');
        buf_puts(&h, nb);
        r = diff_files(na, nb, h.p);
        buf_free(&h);
        return r;
    }
    return diff_files(na, nb, NULL);
}

int main(int argc, char **argv)
{
    int i = 1;

    progname = "diff";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o;
        if (!strcmp(argv[i], "-U") && i + 1 < argc) {
            unified = 1;
            context = atoi(argv[++i]);
            continue;
        }
        for (o = argv[i] + 1; *o; o++) {
            if (*o == 'u')
                unified = 1;
            else if (*o == 'q')
                quiet = 1;
            else if (*o == 'r')
                recursive = 1;
            else {
                warn("unknown option %s", argv[i]);
                return 2;
            }
        }
    }
    if (argc - i != 2)
        usage("[-qur] [-U n] file1 file2");
    i = diff_paths(argv[i], argv[i + 1], 0);
    if (fflush(stdout))
        return 2;
    return i;
}
