/* grep [-EFGicvnlLqshHowxr] [-e pattern] [-f file] [pattern] [file...]
 * Our own regular expression engine (lib/regex.c). */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "fsutil.h"
#include "regex.h"
#include "util.h"

static int ere, fixed, icase, count, invert, number, list, list_without, quiet, silent,
    only, word, whole, recursive, show_name = -1, matched_any, error_any;

static struct vec patterns;
static struct re **res;

static void add_patterns(const char *s)
{
    const char *nl;
    while ((nl = strchr(s, '\n')) != NULL) {
        vec_add(&patterns, xstrndup(s, (size_t)(nl - s)));
        s = nl + 1;
    }
    vec_add(&patterns, xstrdup(s));
}

static int word_char(int c) { return isalnum(c) || c == '_'; }

/* The leftmost-longest match of any pattern at or after `from`. */
static int find(const char *s, size_t len, size_t from, size_t *so, size_t *eo)
{
    int i, found = 0;

    for (i = 0; i < patterns.n; i++) {
        size_t m[2 * RE_NSUB], a, b, at = from;
        for (;;) {
            if (fixed) {
                size_t n = strlen(patterns.v[i]), k = 0;
                for (a = at; a + n <= len; a++) {
                    for (k = 0; k < n; k++) {
                        int x = (unsigned char)s[a + k], y = (unsigned char)patterns.v[i][k];
                        if (x != y && (!icase || tolower(x) != tolower(y)))
                            break;
                    }
                    if (k == n)
                        break;
                }
                if (a + n > len)
                    break;
                b = a + n;
            } else {
                if (!re_search(res[i], s, len, at, 0, m))
                    break;
                a = m[0];
                b = m[1];
            }
            if (whole && (a != 0 || b != len)) {
                if (a == 0 && !fixed) {
                    at = len + 1;
                    break;
                }
                if (a == 0 || !fixed)
                    break;
                at = a + 1;
                continue;
            }
            if (word && ((a > 0 && word_char((unsigned char)s[a - 1])) ||
                         (b < len && word_char((unsigned char)s[b])))) {
                if (a >= len)
                    break;
                at = a + 1;
                continue;
            }
            if (!found || a < *so || (a == *so && b > *eo)) {
                found = 1;
                *so = a;
                *eo = b;
            }
            break;
        }
    }
    return found;
}

static void search_stream(FILE *f, const char *name)
{
    struct buf line = { NULL, 0, 0 };
    unsigned long n = 0, hits = 0;

    while (read_line(f, &line, NULL)) {
        size_t so = 0, eo = 0;
        int hit = find(line.p, line.n, 0, &so, &eo);
        n++;
        if (hit == invert)
            continue;
        hits++;
        matched_any = 1;
        if (quiet)
            exit(0);
        if (list || list_without)
            break;
        if (count)
            continue;
        if (only) {
            size_t at = 0;
            while (!invert && at <= line.n && find(line.p, line.n, at, &so, &eo)) {
                if (eo > so) {
                    if (show_name > 0)
                        printf("%s:", name);
                    if (number)
                        printf("%lu:", n);
                    fwrite(line.p + so, 1, eo - so, stdout);
                    putchar('\n');
                    at = eo;
                } else {
                    at = so + 1;
                }
            }
            continue;
        }
        if (show_name > 0)
            printf("%s:", name);
        if (number)
            printf("%lu:", n);
        fwrite(line.p, 1, line.n, stdout);
        putchar('\n');
    }
    if ((list && hits) || (list_without && !hits))
        puts(name);
    else if (count && !list && !list_without) {
        if (show_name > 0)
            printf("%s:", name);
        printf("%lu\n", hits);
    }
    buf_free(&line);
}

static void search_path(const char *path)
{
    struct stat st;
    FILE *f;

    if (strcmp(path, "-") && !stat(path, &st) && S_ISDIR(st.st_mode)) {
        struct vec names = { NULL, 0, 0 };
        int i;
        if (!recursive) {
            if (!silent)
                warn("%s: is a directory", path);
            error_any = 1;
            return;
        }
        if (list_names(path, &names)) {
            warn_errno(path);
            error_any = 1;
            return;
        }
        for (i = 0; i < names.n; i++) {
            char *p = path_join(path, names.v[i]);
            search_path(p);
            free(p);
        }
        vec_free(&names);
        return;
    }
    if (silent) {
        f = strcmp(path, "-") ? fopen(path, "r") : stdin;
    } else {
        f = open_input(path);
    }
    if (!f) {
        error_any = 1;
        return;
    }
    search_stream(f, strcmp(path, "-") ? path : "(standard input)");
    close_input(f);
}

int main(int argc, char **argv)
{
    int i = 1, have = 0, k;
    const char *base;

    progname = "grep";
    base = argc ? path_base(argv[0]) : "grep";
    ere = !strcmp(base, "egrep");
    fixed = !strcmp(base, "fgrep");
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o;
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (o = argv[i] + 1; *o; o++) {
            switch (*o) {
            case 'E': ere = 1; break;
            case 'F': fixed = 1; break;
            case 'G': ere = fixed = 0; break;
            case 'i': icase = 1; break;
            case 'c': count = 1; break;
            case 'v': invert = 1; break;
            case 'n': number = 1; break;
            case 'l': list = 1; break;
            case 'L': list_without = 1; break;
            case 'q': quiet = 1; break;
            case 's': silent = 1; break;
            case 'o': only = 1; break;
            case 'w': word = 1; break;
            case 'x': whole = 1; break;
            case 'r': case 'R': recursive = 1; break;
            case 'h': show_name = 0; break;
            case 'H': show_name = 1; break;
            case 'e': case 'f': {
                const char *arg = o[1] ? o + 1 : (i + 1 < argc ? argv[++i] : NULL);
                if (!arg)
                    usage("[options] pattern [file...]");
                if (*o == 'e') {
                    add_patterns(arg);
                } else {
                    FILE *f = open_input(arg);
                    struct buf b = { NULL, 0, 0 };
                    if (!f)
                        return 2;
                    while (read_line(f, &b, NULL))
                        vec_add(&patterns, xstrdup(b.p));
                    close_input(f);
                }
                have = 1;
                goto next_argument;
            }
            default:
                usage("[-EFGicvnlLqshHowxr] [-e pattern] [-f file] [pattern] [file...]");
            }
        }
next_argument:;
    }
    if (!have) {
        if (i >= argc)
            usage("[options] pattern [file...]");
        add_patterns(argv[i++]);
    }
    if (!fixed) {
        res = xmalloc((size_t)patterns.n * sizeof *res);
        for (k = 0; k < patterns.n; k++) {
            const char *err = NULL;
            res[k] = re_compile(patterns.v[k], (ere ? RE_EXTENDED : 0) | (icase ? RE_ICASE : 0), &err);
            if (!res[k])
                die(2, "%s", err);
        }
    }
    if (show_name < 0)
        show_name = argc - i > 1 || recursive;
    if (i >= argc)
        search_path(recursive ? "." : "-");
    for (; i < argc; i++)
        search_path(argv[i]);
    if (finish_output(0))
        return 2;
    return error_any ? 2 : !matched_any;
}
