/* make: a small make for building this system.
 *   make [-BeiknsSj] [-C dir] [-f file] [VAR=value...] [target...]
 * Rules, pattern and static pattern rules, order-only prerequisites, automatic
 * variables, conditionals, define, include, the usual text functions, and
 * target-specific variables. One job at a time (-j is accepted and ignored). */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "glob.h"
#include "util.h"

static int opt_always, opt_env, opt_ignore, opt_keep, opt_dry, opt_silent;
static int makelevel;
static const char *where_file = "Makefile";
static int where_line;

static void fatal(const char *fmt, const char *arg)
{
    fflush(stdout);
    fprintf(stderr, "make: %s:%d: ", where_file, where_line);
    fprintf(stderr, fmt, arg);
    fprintf(stderr, ".  Stop.\n");
    exit(2);
}

/* ---- variables ---- */

enum { O_DEFAULT, O_ENV, O_FILE, O_CMD, O_OVERRIDE, O_AUTO };

struct var {
    struct var *next;
    char *name, *value;
    int simple, origin, exported, busy;
};

static struct var *vars[128];

static unsigned hash(const char *s)
{
    unsigned h = 5381;
    while (*s)
        h = h * 33 + (unsigned char)*s++;
    return h % 128;
}

static struct var *lookup(const char *name)
{
    struct var *v;
    for (v = vars[hash(name)]; v; v = v->next)
        if (!strcmp(v->name, name))
            return v;
    return NULL;
}

static struct var *define_var(const char *name, const char *value, int simple, int origin)
{
    struct var *v = lookup(name);
    char *copy;

    if (v && (v->origin > origin || (opt_env && v->origin == O_ENV && origin == O_FILE)))
        return v;
    if (!v) {
        unsigned h = hash(name);
        v = xmalloc(sizeof *v);
        memset(v, 0, sizeof *v);
        v->name = xstrdup(name);
        v->next = vars[h];
        vars[h] = v;
    }
    copy = xstrdup(value);
    free(v->value);
    v->value = copy;
    v->simple = simple;
    v->origin = origin;
    if (origin == O_CMD || origin == O_ENV)
        v->exported = 1;
    return v;
}

/* ---- expansion ---- */

struct autos {
    const char *target, *first, *stem;
    struct vec *all, *newer, *order;
};

static struct autos *autos;

static void expand_into(struct buf *out, const char *s, size_t n);
static void parse_text(const char *text, const char *file);

static char *expand_n(const char *s, size_t n)
{
    struct buf b = { NULL, 0, 0 };
    expand_into(&b, s, n);
    buf_str(&b);
    return b.p;
}

static char *expand(const char *s) { return expand_n(s, strlen(s)); }

static int is_space(int c) { return c == ' ' || c == '\t' || c == '\n'; }

/* Next blank-separated word of *p; 0 when there is none. */
static int next_word(const char **p, const char **start, size_t *len)
{
    const char *s = *p;
    while (is_space((unsigned char)*s))
        s++;
    if (!*s)
        return 0;
    *start = s;
    while (*s && !is_space((unsigned char)*s))
        s++;
    *len = (size_t)(s - *start);
    *p = s;
    return 1;
}

static void split_words(const char *s, struct vec *v)
{
    const char *w;
    size_t n;
    while (next_word(&s, &w, &n))
        vec_add(v, xstrndup(w, n));
}

static void add_word(struct buf *b, size_t mark, const char *w, size_t n)
{
    if (b->n > mark)
        buf_addc(b, ' ');
    buf_add(b, w, n);
}

/* Does word match the % pattern? Sets the stem. */
static int match_percent(const char *pat, const char *word, const char **stem, size_t *stem_len)
{
    const char *pc = strchr(pat, '%');
    size_t pre, suf, n = strlen(word);

    if (!pc) {
        *stem = word;
        *stem_len = 0;
        return !strcmp(pat, word);
    }
    pre = (size_t)(pc - pat);
    suf = strlen(pc + 1);
    if (n < pre + suf || memcmp(word, pat, pre) || memcmp(word + n - suf, pc + 1, suf))
        return 0;
    *stem = word + pre;
    *stem_len = n - pre - suf;
    return 1;
}

static void subst_percent(struct buf *out, const char *repl, const char *stem, size_t stem_len)
{
    const char *pc = strchr(repl, '%');
    if (!pc) {
        buf_puts(out, repl);
        return;
    }
    buf_add(out, repl, (size_t)(pc - repl));
    buf_add(out, stem, stem_len);
    buf_puts(out, pc + 1);
}

static void patsubst(struct buf *out, const char *pat, const char *repl, const char *text)
{
    struct vec words = { NULL, 0, 0 };
    size_t mark = out->n;
    int i;

    split_words(text, &words);
    for (i = 0; i < words.n; i++) {
        const char *stem;
        size_t len;
        if (out->n > mark)
            buf_addc(out, ' ');
        if (match_percent(pat, words.v[i], &stem, &len))
            subst_percent(out, repl, stem, len);
        else
            buf_puts(out, words.v[i]);
    }
    vec_free(&words);
}

static void shell_output(struct buf *out, const char *cmd);

static char *absolute(const char *path)
{
    char cwd[1024];
    struct buf b = { NULL, 0, 0 };
    const char *p;
    char *full, *r;

    if (*path == '/')
        full = xstrdup(path);
    else {
        if (!getcwd(cwd, sizeof cwd))
            strcpy(cwd, ".");
        full = path_join(cwd, path);
    }
    for (p = full; *p;) {
        const char *e = strchr(p, '/');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n == 2 && !memcmp(p, "..", 2)) {
            while (b.n && b.p[b.n - 1] != '/')
                b.n--;
            if (b.n)
                b.n--;
        } else if (n && !(n == 1 && *p == '.')) {
            buf_addc(&b, '/');
            buf_add(&b, p, n);
        }
        p += n + (e != NULL);
    }
    if (!b.n)
        buf_addc(&b, '/');
    buf_addc(&b, 0);
    r = xstrdup(b.p);
    buf_free(&b);
    free(full);
    return r;
}

/* The path-part functions, one word at a time. */
static void path_function(struct buf *out, const char *fn, const char *text)
{
    struct vec words = { NULL, 0, 0 };
    size_t mark = out->n;
    int i;

    split_words(text, &words);
    for (i = 0; i < words.n; i++) {
        const char *w = words.v[i], *slash = strrchr(w, '/');
        const char *base = slash ? slash + 1 : w, *dot = strrchr(base, '.');
        if (!strcmp(fn, "dir")) {
            add_word(out, mark, slash ? w : "./", slash ? (size_t)(base - w) : 2);
        } else if (!strcmp(fn, "notdir")) {
            add_word(out, mark, base, strlen(base));
        } else if (!strcmp(fn, "suffix")) {
            if (dot)
                add_word(out, mark, dot, strlen(dot));
        } else if (!strcmp(fn, "basename")) {
            add_word(out, mark, w, dot ? (size_t)(dot - w) : strlen(w));
        } else {
            struct stat st;
            char *a = absolute(w);
            if (!strcmp(fn, "abspath") || !stat(a, &st))
                add_word(out, mark, a, strlen(a));
            free(a);
        }
    }
    vec_free(&words);
}

static const struct { const char *name; int args; } functions[] = {
    { "subst", 3 }, { "patsubst", 3 }, { "strip", 1 }, { "findstring", 2 }, { "filter", 2 },
    { "filter-out", 2 }, { "sort", 1 }, { "word", 2 }, { "wordlist", 3 }, { "words", 1 },
    { "firstword", 1 }, { "lastword", 1 }, { "dir", 1 }, { "notdir", 1 }, { "suffix", 1 },
    { "basename", 1 }, { "addsuffix", 2 }, { "addprefix", 2 }, { "join", 2 }, { "wildcard", 1 },
    { "realpath", 1 }, { "abspath", 1 }, { "if", 3 }, { "or", 100 }, { "and", 100 },
    { "foreach", 3 }, { "call", 100 }, { "value", 1 }, { "eval", 1 }, { "origin", 1 },
    { "flavor", 1 }, { "shell", 1 }, { "error", 1 }, { "warning", 1 }, { "info", 1 },
};

/* Splits at top-level commas into at most max pieces, unexpanded. */
static void split_args(const char *s, size_t n, int max, struct vec *out)
{
    size_t i, start = 0;
    int depth = 0;

    for (i = 0; i < n; i++) {
        if (s[i] == '(' || s[i] == '{')
            depth++;
        else if (s[i] == ')' || s[i] == '}')
            depth--;
        else if (s[i] == ',' && !depth && out->n + 1 < max) {
            vec_add(out, xstrndup(s + start, i - start));
            start = i + 1;
        }
    }
    vec_add(out, xstrndup(s + start, n - start));
}

static void function(struct buf *out, const char *fn, const char *args, size_t n, int max)
{
    struct vec raw = { NULL, 0, 0 }, a = { NULL, 0, 0 };
    size_t mark = out->n;
    int i;

    split_args(args, n, max, &raw);
    /* if, or, and, foreach expand their arguments only as needed */
    if (!strcmp(fn, "if")) {
        char *c = expand(raw.v[0]), *t = c;
        while (is_space((unsigned char)*t))
            t++;
        if (*t ? raw.n > 1 : raw.n > 2) {
            const char *branch = raw.v[*t ? 1 : 2];
            expand_into(out, branch, strlen(branch));
        }
        free(c);
    } else if (!strcmp(fn, "or") || !strcmp(fn, "and")) {
        char *last = NULL;
        for (i = 0; i < raw.n; i++) {
            free(last);
            last = expand(raw.v[i]);
            if (fn[0] == 'o' ? *last != 0 : !*last)
                break;
        }
        if (last)
            buf_puts(out, last);
        free(last);
    } else if (!strcmp(fn, "foreach") && raw.n == 3) {
        char *name = expand(raw.v[0]), *list = expand(raw.v[1]), *saved = NULL;
        struct var *v = lookup(name);
        int origin = 0, simple = 0;
        const char *p = list, *w;
        size_t len;
        if (v) {
            saved = xstrdup(v->value);
            origin = v->origin;
            simple = v->simple;
        }
        while (next_word(&p, &w, &len)) {
            char *word = xstrndup(w, len);
            v = define_var(name, "", 1, O_AUTO);
            free(v->value);
            v->value = word;
            if (out->n > mark)
                buf_addc(out, ' ');
            expand_into(out, raw.v[2], strlen(raw.v[2]));
        }
        v = lookup(name);
        if (v) {
            free(v->value);
            v->value = saved ? saved : xstrdup("");
            v->origin = saved ? origin : O_DEFAULT;
            v->simple = saved ? simple : 1;
        }
        free(name);
        free(list);
    } else {
        for (i = 0; i < raw.n; i++)
            vec_add(&a, expand(raw.v[i]));
        while (a.n < 3)
            vec_add(&a, xstrdup(""));
        if (!strcmp(fn, "subst")) {
            const char *s = a.v[2], *hit;
            size_t len = strlen(a.v[0]);
            while (len && (hit = strstr(s, a.v[0])) != NULL) {
                buf_add(out, s, (size_t)(hit - s));
                buf_puts(out, a.v[1]);
                s = hit + len;
            }
            buf_puts(out, s);
            if (!len)
                buf_puts(out, a.v[1]);
        } else if (!strcmp(fn, "patsubst")) {
            patsubst(out, a.v[0], a.v[1], a.v[2]);
        } else if (!strcmp(fn, "strip")) {
            const char *p = a.v[0], *w;
            size_t len;
            while (next_word(&p, &w, &len))
                add_word(out, mark, w, len);
        } else if (!strcmp(fn, "findstring")) {
            if (strstr(a.v[1], a.v[0]))
                buf_puts(out, a.v[0]);
        } else if (!strcmp(fn, "filter") || !strcmp(fn, "filter-out")) {
            struct vec pats = { NULL, 0, 0 }, words = { NULL, 0, 0 };
            int k, keep = !fn[6];
            split_words(a.v[0], &pats);
            split_words(a.v[1], &words);
            for (i = 0; i < words.n; i++) {
                int hit = 0;
                const char *stem;
                size_t len;
                for (k = 0; k < pats.n && !hit; k++)
                    hit = match_percent(pats.v[k], words.v[i], &stem, &len);
                if (hit == keep)
                    add_word(out, mark, words.v[i], strlen(words.v[i]));
            }
            vec_free(&pats);
            vec_free(&words);
        } else if (!strcmp(fn, "sort")) {
            struct vec words = { NULL, 0, 0 };
            split_words(a.v[0], &words);
            vec_sort(&words);
            for (i = 0; i < words.n; i++)
                if (!i || strcmp(words.v[i], words.v[i - 1]))
                    add_word(out, mark, words.v[i], strlen(words.v[i]));
            vec_free(&words);
        } else if (!strcmp(fn, "word") || !strcmp(fn, "wordlist") || !strcmp(fn, "words") ||
                   !strcmp(fn, "firstword") || !strcmp(fn, "lastword")) {
            struct vec words = { NULL, 0, 0 };
            long from = 1, to = 1;
            split_words(a.v[fn[4] == 's' ? 0 : fn[4] == 'l' ? 2 : fn[0] == 'w' ? 1 : 0], &words);
            if (!strcmp(fn, "words")) {
                char num[32];
                sprintf(num, "%d", words.n);
                buf_puts(out, num);
            } else {
                if (!strcmp(fn, "lastword"))
                    from = to = words.n;
                else if (strcmp(fn, "firstword"))
                    from = to = strtol(a.v[0], NULL, 10);
                if (!strcmp(fn, "wordlist"))
                    to = strtol(a.v[1], NULL, 10);
                for (; from >= 1 && from <= to && from <= words.n; from++)
                    add_word(out, mark, words.v[from - 1], strlen(words.v[from - 1]));
            }
            vec_free(&words);
        } else if (!strcmp(fn, "addsuffix") || !strcmp(fn, "addprefix")) {
            const char *p = a.v[1], *w;
            size_t len;
            while (next_word(&p, &w, &len)) {
                if (out->n > mark)
                    buf_addc(out, ' ');
                if (fn[3] == 'p')
                    buf_puts(out, a.v[0]);
                buf_add(out, w, len);
                if (fn[3] == 's')
                    buf_puts(out, a.v[0]);
            }
        } else if (!strcmp(fn, "join")) {
            struct vec x = { NULL, 0, 0 }, y = { NULL, 0, 0 };
            split_words(a.v[0], &x);
            split_words(a.v[1], &y);
            for (i = 0; i < x.n || i < y.n; i++) {
                if (out->n > mark)
                    buf_addc(out, ' ');
                if (i < x.n)
                    buf_puts(out, x.v[i]);
                if (i < y.n)
                    buf_puts(out, y.v[i]);
            }
            vec_free(&x);
            vec_free(&y);
        } else if (!strcmp(fn, "dir") || !strcmp(fn, "notdir") || !strcmp(fn, "suffix") ||
                   !strcmp(fn, "basename") || !strcmp(fn, "realpath") || !strcmp(fn, "abspath")) {
            path_function(out, fn, a.v[0]);
        } else if (!strcmp(fn, "wildcard")) {
            struct vec pats = { NULL, 0, 0 }, found = { NULL, 0, 0 };
            split_words(a.v[0], &pats);
            for (i = 0; i < pats.n; i++) {
                struct stat st;
                if (pat_has_magic(pats.v[i]))
                    glob_expand(pats.v[i], &found);
                else if (!stat(pats.v[i], &st))
                    vec_add(&found, xstrdup(pats.v[i]));
            }
            for (i = 0; i < found.n; i++)
                add_word(out, mark, found.v[i], strlen(found.v[i]));
            vec_free(&pats);
            vec_free(&found);
        } else if (!strcmp(fn, "call")) {
            struct var *v = lookup(a.v[0]);
            if (v) {
                struct var saved[10];
                char num[2];
                int k;
                for (k = 0; k < 10; k++) {
                    struct var *p;
                    num[0] = (char)('0' + k);
                    num[1] = 0;
                    p = lookup(num);
                    saved[k].value = p ? xstrdup(p->value) : NULL;
                    saved[k].origin = p ? p->origin : O_DEFAULT;
                    p = define_var(num, "", 1, O_AUTO);
                    free(p->value);
                    p->value = xstrdup(k < raw.n ? a.v[k] : "");
                }
                if (v->simple)
                    buf_puts(out, v->value);
                else
                    expand_into(out, v->value, strlen(v->value));
                for (k = 0; k < 10; k++) {
                    struct var *p;
                    num[0] = (char)('0' + k);
                    num[1] = 0;
                    p = lookup(num);
                    free(p->value);
                    p->value = saved[k].value ? saved[k].value : xstrdup("");
                    p->origin = saved[k].origin;
                }
            }
        } else if (!strcmp(fn, "value")) {
            struct var *v = lookup(a.v[0]);
            if (v)
                buf_puts(out, v->value);
        } else if (!strcmp(fn, "origin")) {
            static const char *const names[] = { "default", "environment", "file",
                                                 "command line", "override", "automatic" };
            struct var *v = lookup(a.v[0]);
            buf_puts(out, v ? names[v->origin] : "undefined");
        } else if (!strcmp(fn, "flavor")) {
            struct var *v = lookup(a.v[0]);
            buf_puts(out, v ? (v->simple ? "simple" : "recursive") : "undefined");
        } else if (!strcmp(fn, "eval")) {
            parse_text(a.v[0], where_file);
        } else if (!strcmp(fn, "shell")) {
            shell_output(out, a.v[0]);
        } else if (!strcmp(fn, "error")) {
            fatal("*** %s", a.v[0]);
        } else if (!strcmp(fn, "warning")) {
            fflush(stdout);
            fprintf(stderr, "%s:%d: %s\n", where_file, where_line, a.v[0]);
        } else if (!strcmp(fn, "info")) {
            puts(a.v[0]);
            fflush(stdout);
        }
    }
    vec_free(&raw);
    vec_free(&a);
}

static void join_vec(struct buf *out, const struct vec *v, int unique, int part)
{
    int i, k;
    size_t mark = out->n;

    for (i = 0; v && i < v->n; i++) {
        for (k = 0; unique && k < i; k++)
            if (!strcmp(v->v[k], v->v[i]))
                break;
        if (unique && k < i)
            continue;
        if (part) {
            const char *slash = strrchr(v->v[i], '/');
            if (part == 'D')
                add_word(out, mark, slash ? v->v[i] : ".", slash ? (size_t)(slash - v->v[i]) : 1);
            else
                add_word(out, mark, slash ? slash + 1 : v->v[i], strlen(slash ? slash + 1 : v->v[i]));
        } else {
            add_word(out, mark, v->v[i], strlen(v->v[i]));
        }
    }
}

/* The value of a variable reference by name (automatic ones included). */
static void reference(struct buf *out, const char *name)
{
    struct var *v;

    if (autos && name[0] && strchr("@<^?+*|", name[0]) &&
        (!name[1] || ((name[1] == 'D' || name[1] == 'F') && !name[2]))) {
        struct vec one = { NULL, 0, 0 };
        int part = name[1];
        switch (name[0]) {
        case '@': vec_add(&one, xstrdup(autos->target)); break;
        case '<':
            if (autos->first)
                vec_add(&one, xstrdup(autos->first));
            break;
        case '*':
            if (autos->stem)
                vec_add(&one, xstrdup(autos->stem));
            break;
        case '^': join_vec(out, autos->all, 1, part); return;
        case '+': join_vec(out, autos->all, 0, part); return;
        case '?': join_vec(out, autos->newer, 1, part); return;
        default: join_vec(out, autos->order, 1, part); return;
        }
        join_vec(out, &one, 0, part);
        vec_free(&one);
        return;
    }
    v = lookup(name);
    if (!v)
        return;
    if (v->simple) {
        buf_puts(out, v->value);
        return;
    }
    if (v->busy > 40)
        fatal("recursive variable '%s' references itself", name);
    v->busy++;
    {
        char *copy = xstrdup(v->value);     /* $(eval) may redefine it */
        expand_into(out, copy, strlen(copy));
        free(copy);
    }
    v->busy--;
}

static void expand_into(struct buf *out, const char *s, size_t n)
{
    size_t i = 0;

    while (i < n) {
        char open, close;
        size_t start, j, k;
        int depth = 1;

        if (s[i] != '$') {
            buf_addc(out, s[i++]);
            continue;
        }
        if (++i >= n)
            break;
        if (s[i] == '$') {
            buf_addc(out, '$');
            i++;
            continue;
        }
        if (s[i] != '(' && s[i] != '{') {
            char name[2];
            name[0] = s[i++];
            name[1] = 0;
            reference(out, name);
            continue;
        }
        open = s[i++];
        close = open == '(' ? ')' : '}';
        start = i;
        for (j = i; j < n; j++) {
            if (s[j] == open)
                depth++;
            else if (s[j] == close && !--depth)
                break;
        }
        if (j >= n)
            fatal("unterminated variable reference%s", "");
        i = j + 1;
        /* a function call? */
        for (k = start; k < j && !is_space((unsigned char)s[k]); k++)
            ;
        if (k < j) {
            size_t f;
            for (f = 0; f < sizeof functions / sizeof *functions; f++)
                if (strlen(functions[f].name) == k - start &&
                    !memcmp(functions[f].name, s + start, k - start))
                    break;
            if (f < sizeof functions / sizeof *functions) {
                while (k < j && is_space((unsigned char)s[k]))
                    k++;
                function(out, functions[f].name, s + k, j - k, functions[f].args);
                continue;
            }
        }
        {
            char *name = expand_n(s + start, j - start);
            char *colon = strchr(name, ':'), *eq = colon ? strchr(colon, '=') : NULL;
            if (eq) {                   /* $(NAME:from=to) */
                struct buf value = { NULL, 0, 0 }, from = { NULL, 0, 0 }, to = { NULL, 0, 0 };
                *colon = 0;
                *eq = 0;
                reference(&value, name);
                if (!strchr(colon + 1, '%')) {
                    buf_addc(&from, '%');
                    buf_addc(&to, '%');
                }
                buf_puts(&from, colon + 1);
                buf_puts(&to, eq + 1);
                patsubst(out, buf_str(&from), buf_str(&to), buf_str(&value));
                buf_free(&value);
                buf_free(&from);
                buf_free(&to);
            } else {
                reference(out, name);
            }
            free(name);
        }
    }
}

/* ---- running commands ---- */

static void export_environment(void)
{
    int i;
    for (i = 0; i < 128; i++) {
        struct var *v;
        for (v = vars[i]; v; v = v->next)
            if (v->exported) {
                struct buf b = { NULL, 0, 0 };
                if (v->simple)
                    buf_puts(&b, v->value);
                else
                    expand_into(&b, v->value, strlen(v->value));
                setenv(v->name, buf_str(&b), 1);
                buf_free(&b);
            }
    }
}

static const char *shell_path(void)
{
    struct var *v = lookup("SHELL");
    return v && *v->value ? v->value : "/bin/sh";
}

static int run_shell(const char *cmd, int out_fd)
{
    pid_t pid;
    int status = 0;

    fflush(stdout);
    fflush(stderr);
    pid = fork();
    if (pid == 0) {
        if (out_fd >= 0) {
            dup2(out_fd, 1);
            close(out_fd);
        }
        export_environment();
        execl(shell_path(), shell_path(), "-c", cmd, (char *)NULL);
        warn_errno(shell_path());
        _exit(127);
    }
    if (pid < 0) {
        warn_errno("fork");
        return 127 << 8;
    }
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
        ;
    return status;
}

static void shell_output(struct buf *out, const char *cmd)
{
    int fds[2], status = 0;
    pid_t pid;
    struct buf b = { NULL, 0, 0 };
    size_t i;

    if (pipe(fds))
        return;
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], 1);
        close(fds[1]);
        /* exporting could expand a variable that calls $(shell): keep it simple */
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    read_all(fds[0], &b);
    close(fds[0]);
    if (pid > 0)
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
            ;
    while (b.n && b.p[b.n - 1] == '\n')
        b.n--;
    for (i = 0; i < b.n; i++)
        buf_addc(out, b.p[i] == '\n' ? ' ' : b.p[i]);
    buf_free(&b);
}

/* ---- rules ---- */

struct recipe {
    struct vec lines;
    const char *file;
    int line, refs;
};

struct specific {
    struct specific *next;
    char *name, *value;
    char op;                    /* '=', ':', '+', '?' */
};

struct target {
    struct target *next;
    char *name;
    struct vec deps, order;
    struct recipe *recipe;
    char *stem;                 /* from a static pattern rule */
    struct specific *vars;
    int phony, state, failed, rebuilt;
    int mentioned;              /* some rule has it as a target */
};

struct pattern {
    struct pattern *next;
    char *target;
    struct vec deps, order;
    struct recipe *recipe;
    int builtin;
    int busy;                   /* being tried further up in the chain */
};

static struct target *targets[256];
static struct pattern *patterns, **pattern_tail = &patterns;
static char *default_goal;
static int delete_on_error;

static struct target *get_target(const char *name, int create)
{
    unsigned h = hash(name) * 2 % 256;
    struct target *t;

    for (t = targets[h]; t; t = t->next)
        if (!strcmp(t->name, name))
            return t;
    if (!create)
        return NULL;
    t = xmalloc(sizeof *t);
    memset(t, 0, sizeof *t);
    t->name = xstrdup(name);
    t->next = targets[h];
    targets[h] = t;
    return t;
}

static void add_pattern(const char *target, const struct vec *deps, const struct vec *order,
                        struct recipe *r, int builtin)
{
    struct pattern *p = xmalloc(sizeof *p);
    int i;

    memset(p, 0, sizeof *p);
    p->target = xstrdup(target);
    for (i = 0; i < deps->n; i++)
        vec_add(&p->deps, xstrdup(deps->v[i]));
    for (i = 0; i < order->n; i++)
        vec_add(&p->order, xstrdup(order->v[i]));
    p->recipe = r;
    p->builtin = builtin;
    if (builtin) {
        *pattern_tail = p;
        pattern_tail = &p->next;
    } else {                    /* user rules go before the built-in ones */
        struct pattern **at = &patterns;
        while (*at && !(*at)->builtin)
            at = &(*at)->next;
        p->next = *at;
        *at = p;
        if (!p->next)
            pattern_tail = &p->next;
    }
}

/* ---- reading makefiles ---- */

struct cond {
    int active;             /* lines here are read */
    int done;               /* some branch has been taken */
    int outer;              /* the enclosing state was active */
};

#define MAXCOND 64

/* One logical line starting at *p. For recipe lines the backslash-newlines are
 * kept (dropping the tab that follows); elsewhere they become one space. */
static int logical_line(const char **p, struct buf *b, int *lines)
{
    const char *s = *p;
    int recipe = *s == '\t';

    if (!*s)
        return 0;
    b->n = 0;
    buf_add(b, "", 0);
    for (;;) {
        const char *nl = strchr(s, '\n');
        size_t len = nl ? (size_t)(nl - s) : strlen(s), back = 0;

        while (back < len && s[len - 1 - back] == '\\')
            back++;
        ++*lines;
        if (!nl || !(back & 1)) {
            buf_add(b, s, len);
            s += len + (nl != NULL);
            break;
        }
        if (recipe) {
            buf_add(b, s, len);
            buf_addc(b, '\n');
            s = nl + 1;
            if (*s == '\t')
                s++;
        } else {
            buf_add(b, s, len - 1);
            while (b->n && (b->p[b->n - 1] == ' ' || b->p[b->n - 1] == '\t'))
                b->n--;
            buf_addc(b, ' ');
            s = nl + 1;
            while (*s == ' ' || *s == '\t')
                s++;
        }
    }
    b->p[b->n] = 0;
    *p = s;
    return 1;
}

static void strip_comment(char *s)
{
    int depth = 0;
    char *d = s;

    for (; *s; s++) {
        if (s[0] == '$' && (s[1] == '(' || s[1] == '{')) {
            depth++;
            *d++ = *s++;
        } else if (depth && (*s == ')' || *s == '}')) {
            depth--;
        } else if (*s == '\\' && s[1] == '#') {
            s++;
        } else if (*s == '#' && !depth) {
            break;
        }
        *d++ = *s;
    }
    *d = 0;
}

static char *trim(char *s)
{
    char *e;
    while (is_space((unsigned char)*s))
        s++;
    e = s + strlen(s);
    while (e > s && is_space((unsigned char)e[-1]))
        *--e = 0;
    return s;
}

/* Does the line start with the directive? Returns its argument. */
static char *directive(char *line, const char *word)
{
    size_t n = strlen(word);
    if (strncmp(line, word, n) || (line[n] && !is_space((unsigned char)line[n]) && line[n] != '('))
        return NULL;
    line += n;
    while (is_space((unsigned char)*line))
        line++;
    return line;
}

static int condition(const char *kind, char *arg)
{
    if (!strcmp(kind, "ifdef") || !strcmp(kind, "ifndef")) {
        char *name = expand(arg);
        struct var *v = lookup(trim(name));
        int r = v && *v->value;
        free(name);
        return kind[2] == 'd' ? r : !r;
    } else {
        char *a = NULL, *b = NULL, *x, *y, *p;
        int r;
        arg = trim(arg);
        if (*arg == '(') {
            size_t n = strlen(arg);
            int depth = 0;
            if (arg[n - 1] != ')')
                fatal("syntax error in conditional%s", "");
            arg[n - 1] = 0;
            for (p = arg + 1; *p; p++) {
                if (*p == '(' || *p == '{')
                    depth++;
                else if (*p == ')' || *p == '}')
                    depth--;
                else if (*p == ',' && !depth)
                    break;
            }
            if (!*p)
                fatal("syntax error in conditional%s", "");
            *p = 0;
            a = arg + 1;
            b = p + 1;
        } else if (*arg == '"' || *arg == '\'') {
            p = strchr(arg + 1, *arg);
            if (!p)
                fatal("syntax error in conditional%s", "");
            *p = 0;
            a = arg + 1;
            b = trim(p + 1);
            if ((*b != '"' && *b != '\'') || !(p = strchr(b + 1, *b)))
                fatal("syntax error in conditional%s", "");
            *p = 0;
            b++;
        } else {
            fatal("syntax error in conditional%s", "");
        }
        x = expand(a);
        y = expand(b);
        r = !strcmp(trim(x), trim(y));
        free(x);
        free(y);
        return kind[2] == 'n' ? !r : r;
    }
}

static void assign(const char *name, const char *value, char op, int origin, int exported)
{
    struct var *v = lookup(name);

    if (op == '?') {
        if (!v)
            v = define_var(name, value, 0, origin);
    } else if (op == ':') {
        char *x = expand(value);
        v = define_var(name, x, 1, origin);
        free(x);
    } else if (op == '!') {
        struct buf b = { NULL, 0, 0 };
        char *x = expand(value);
        shell_output(&b, x);
        v = define_var(name, buf_str(&b), 0, origin);
        buf_free(&b);
        free(x);
    } else if (op == '+' && v) {
        struct buf b = { NULL, 0, 0 };
        char *x = v->simple ? expand(value) : xstrdup(value);
        buf_puts(&b, v->value);
        if (b.n)
            buf_addc(&b, ' ');
        buf_puts(&b, x);
        v = define_var(name, buf_str(&b), v->simple, origin > v->origin ? origin : v->origin);
        free(x);
        buf_free(&b);
    } else {
        v = define_var(name, value, 0, origin);
    }
    if (exported && v)
        v->exported = 1;
}

/* Finds the assignment operator or the rule colon outside references. Returns
 * the position of '=' or ':', or NULL. */
static char *find_separator(char *s)
{
    int depth = 0;

    for (; *s; s++) {
        if (s[0] == '$' && (s[1] == '(' || s[1] == '{')) {
            depth++;
            s++;
        } else if (depth) {
            if (*s == '(' || *s == '{')
                depth++;
            else if (*s == ')' || *s == '}')
                depth--;
        } else if (*s == '=') {
            return s;
        } else if (*s == ':') {
            if (s[1] == '=')
                return s + 1;
            if (s[1] == ':' && s[2] == '=')
                return s + 2;
            return s;
        }
    }
    return NULL;
}

/* If line is an assignment, splits it: name, operator, value. */
static int split_assignment(char *line, char **name, char *op, char **value)
{
    char *eq = find_separator(line), *end;

    if (!eq || *eq != '=')
        return 0;
    end = eq;
    *op = '=';
    if (end > line && strchr(":?+!", end[-1])) {
        *op = end[-1];
        end--;
        if (*op == ':' && end > line && end[-1] == ':')
            end--;
    }
    *end = 0;
    *name = trim(line);
    *value = eq + 1;
    while (**value == ' ' || **value == '\t')
        (*value)++;
    return 1;
}

struct rulectx {
    struct vec targets;
    struct vec deps, order;
    struct recipe *recipe;
    char *static_pattern;
    int active, double_colon;
};

/* The rule being read is complete: record it. */
static void end_rule(struct rulectx *r)
{
    int i, k;

    if (!r->active)
        return;
    for (i = 0; i < r->targets.n; i++) {
        const char *name = r->targets.v[i];
        struct target *t;

        if (!strcmp(name, ".PHONY")) {
            for (k = 0; k < r->deps.n; k++)
                get_target(r->deps.v[k], 1)->phony = 1;
            continue;
        }
        if (!strcmp(name, ".DELETE_ON_ERROR"))
            delete_on_error = 1;
        if (name[0] == '.' && !strchr(name, '/') && strchr("SPDIEN", name[1]))
            continue;           /* .SECONDARY, .PRECIOUS, .SUFFIXES, ... */
        if (!r->static_pattern && strchr(name, '%')) {
            add_pattern(name, &r->deps, &r->order, r->recipe, 0);
            continue;
        }
        t = get_target(name, 1);
        t->mentioned = 1;
        if (!default_goal && name[0] != '.')
            default_goal = xstrdup(name);
        if (r->static_pattern) {
            const char *stem;
            size_t len;
            if (!match_percent(r->static_pattern, name, &stem, &len))
                continue;
            free(t->stem);
            t->stem = xstrndup(stem, len);
        }
        {
            struct vec deps = { NULL, 0, 0 };
            const struct vec *lists[2];
            int which;
            lists[0] = &r->deps;
            lists[1] = &r->order;
            for (which = 0; which < 2; which++) {
                struct vec *dst = which ? &t->order : &t->deps;
                for (k = 0; k < lists[which]->n; k++) {
                    struct buf b = { NULL, 0, 0 };
                    if (r->static_pattern)
                        subst_percent(&b, lists[which]->v[k], t->stem, strlen(t->stem));
                    else
                        buf_puts(&b, lists[which]->v[k]);
                    vec_add(which ? dst : &deps, xstrdup(buf_str(&b)));
                    buf_free(&b);
                }
            }
            /* the prerequisites of the rule with the recipe come first */
            if (r->double_colon && t->recipe && r->recipe && r->recipe->lines.n)
                fatal("several '::' rules with recipes for '%s' are not supported", name);
            if (r->recipe && r->recipe->lines.n) {
                for (k = 0; k < t->deps.n; k++)
                    vec_add(&deps, xstrdup(t->deps.v[k]));
                vec_free(&t->deps);
                t->deps = deps;
                t->recipe = r->recipe;
            } else {
                for (k = 0; k < deps.n; k++)
                    vec_add(&t->deps, xstrdup(deps.v[k]));
                vec_free(&deps);
            }
        }
    }
    vec_free(&r->targets);
    vec_free(&r->deps);
    vec_free(&r->order);
    free(r->static_pattern);
    memset(r, 0, sizeof *r);
}

static void add_words_glob(const char *text, struct vec *out)
{
    struct vec words = { NULL, 0, 0 };
    int i;

    split_words(text, &words);
    for (i = 0; i < words.n; i++)
        if (!pat_has_magic(words.v[i]) || !glob_expand(words.v[i], out))
            vec_add(out, xstrdup(words.v[i]));
    vec_free(&words);
}

static void rule_line(struct rulectx *r, char *line, char *colon, const char *file)
{
    char *targets_text, *rest = colon + 1, *semi, *x, *p;
    int double_colon = *rest == ':';
    char *name, *value, op;

    if (double_colon)
        rest++;
    *colon = 0;
    targets_text = expand(line);
    add_words_glob(targets_text, &r->targets);
    free(targets_text);
    r->active = 1;
    r->double_colon = double_colon;
    r->recipe = xmalloc(sizeof *r->recipe);
    memset(r->recipe, 0, sizeof *r->recipe);
    r->recipe->file = file;
    r->recipe->line = where_line;

    /* target-specific variable? */
    {
        char *copy = xstrdup(rest), *q = copy;
        int export_it = 0, override = 0;
        for (;;) {
            char *a;
            q = trim(q);
            if ((a = directive(q, "export")) != NULL)
                export_it = 1, q = a;
            else if ((a = directive(q, "override")) != NULL)
                override = 1, q = a;
            else
                break;
        }
        if (split_assignment(q, &name, &op, &value)) {
            int i;
            char *n = expand(name);
            (void)export_it;
            (void)override;
            for (i = 0; i < r->targets.n; i++) {
                struct target *t = get_target(r->targets.v[i], 1);
                struct specific *s = xmalloc(sizeof *s), **tail = &t->vars;
                s->name = xstrdup(n);
                s->value = xstrdup(value);
                s->op = op;
                s->next = NULL;
                while (*tail)
                    tail = &(*tail)->next;
                *tail = s;
            }
            free(n);
            free(copy);
            vec_free(&r->targets);
            r->active = 0;
            return;
        }
        free(copy);
    }

    /* an inline recipe after ';' */
    {
        int depth = 0;
        for (semi = rest; *semi; semi++) {
            if (*semi == '(' || *semi == '{')
                depth++;
            else if (*semi == ')' || *semi == '}')
                depth--;
            else if (*semi == ';' && !depth)
                break;
        }
    }
    if (*semi) {
        *semi++ = 0;
        while (*semi == ' ' || *semi == '\t')
            semi++;
        vec_add(&r->recipe->lines, xstrdup(semi));
    }
    x = expand(rest);
    p = strchr(x, ':');
    if (p) {                    /* targets: target-pattern: prerequisites */
        *p = 0;
        r->static_pattern = xstrdup(trim(x));
        memmove(x, p + 1, strlen(p + 1) + 1);
    }
    p = strchr(x, '|');
    if (p) {
        *p++ = 0;
        add_words_glob(p, &r->order);
    }
    add_words_glob(x, &r->deps);
    free(x);
}

static int read_makefile(const char *path, int optional);

static void parse_text(const char *text, const char *file)
{
    const char *p = text, *saved_file = where_file;
    int saved_line = where_line, lineno = 0;
    struct buf line = { NULL, 0, 0 };
    struct cond conds[MAXCOND];
    int depth = 0, active = 1;
    struct rulectx rule;

    memset(&rule, 0, sizeof rule);
    where_file = file;
    while (logical_line(&p, &line, &lineno)) {
        char *s, *arg, *copy, *name, *value, *sep, op;
        int export_it = 0, origin = O_FILE;

        where_line = lineno;
        if (line.p[0] == '\t' && rule.active) {
            if (active)
                vec_add(&rule.recipe->lines, xstrdup(line.p + 1));
            continue;
        }
        copy = xstrdup(line.p);
        strip_comment(copy);
        s = trim(copy);
        if (!*s) {
            free(copy);
            continue;
        }
        /* conditionals */
        {
            static const char *const kinds[] = { "ifeq", "ifneq", "ifdef", "ifndef" };
            int k, handled = 0;
            for (k = 0; k < 4; k++)
                if ((arg = directive(s, kinds[k])) != NULL) {
                    if (depth == MAXCOND)
                        fatal("conditionals nested too deeply%s", "");
                    conds[depth].outer = active;
                    active = active && condition(kinds[k], arg);
                    conds[depth].active = conds[depth].done = active;
                    depth++;
                    handled = 1;
                    break;
                }
            if (!handled && (arg = directive(s, "else")) != NULL) {
                int take = 1;
                if (!depth)
                    fatal("extraneous 'else'%s", "");
                if (conds[depth - 1].done) {
                    active = 0;
                } else {
                    if (conds[depth - 1].outer && *arg) {
                        take = 0;
                        for (k = 0; k < 4; k++) {
                            char *a = directive(arg, kinds[k]);
                            if (a)
                                take = condition(kinds[k], a);
                        }
                    }
                    active = conds[depth - 1].outer && take;
                    conds[depth - 1].done = active;
                }
                handled = 1;
            }
            if (!handled && directive(s, "endif") != NULL) {
                if (!depth)
                    fatal("extraneous 'endif'%s", "");
                active = conds[--depth].outer;
                handled = 1;
            }
            if (handled) {
                free(copy);
                continue;
            }
        }
        for (;;) {
            if ((arg = directive(s, "export")) != NULL)
                export_it = 1, s = arg;
            else if ((arg = directive(s, "override")) != NULL)
                origin = O_OVERRIDE, s = arg;
            else
                break;
        }
        if ((arg = directive(s, "define")) != NULL) {
            struct buf body = { NULL, 0, 0 };
            int nest = 1, lines = 0;
            char *n, *dname = xstrdup(arg);
            size_t len;
            n = trim(dname);
            len = strlen(n);
            op = '=';
            if (len && n[len - 1] == '=') {
                n[--len] = 0;
                if (len && strchr(":?+", n[len - 1])) {
                    op = n[len - 1];
                    n[--len] = 0;
                }
                n = trim(n);
            }
            for (;;) {
                const char *nl = strchr(p, '\n');
                size_t l = nl ? (size_t)(nl - p) : strlen(p);
                char *t, *probe = xstrndup(p, l);
                if (!*p)
                    fatal("unterminated 'define'%s", "");
                t = trim(probe);
                if (directive(t, "endef"))
                    nest--;
                else if (directive(t, "define"))
                    nest++;
                free(probe);
                if (nest) {
                    if (lines++)
                        buf_addc(&body, '\n');
                    buf_add(&body, p, l);
                }
                p += l + (nl != NULL);
                lineno++;
                if (!nest)
                    break;
            }
            if (active) {
                char *x = expand(n);
                assign(x, buf_str(&body), op, origin, export_it);
                free(x);
            }
            buf_free(&body);
            free(dname);
            free(copy);
            continue;
        }
        if (!active) {
            free(copy);
            continue;
        }
        end_rule(&rule);
        if ((arg = directive(s, "include")) != NULL || (arg = directive(s, "-include")) != NULL ||
            (arg = directive(s, "sinclude")) != NULL) {
            struct vec files = { NULL, 0, 0 };
            char *x = expand(arg);
            int i;
            add_words_glob(x, &files);
            for (i = 0; i < files.n; i++)
                if (read_makefile(files.v[i], *s != 'i'))
                    fatal("%s: No such file or directory", files.v[i]);
            vec_free(&files);
            free(x);
        } else if ((arg = directive(s, "unexport")) != NULL) {
            struct var *v = lookup(arg);
            if (v)
                v->exported = 0;
        } else if (split_assignment(s, &name, &op, &value)) {
            char *n = expand(name);
            assign(n, value, op, origin, export_it);
            free(n);
        } else if (export_it) {
            struct vec names = { NULL, 0, 0 };
            char *x = expand(s);
            int i;
            split_words(x, &names);
            for (i = 0; i < names.n; i++) {
                struct var *v = lookup(names.v[i]);
                if (!v)
                    v = define_var(names.v[i], "", 0, O_FILE);
                v->exported = 1;
            }
            vec_free(&names);
            free(x);
        } else if ((sep = find_separator(s)) != NULL && *sep == ':') {
            rule_line(&rule, s, sep, file);
        } else {
            char *x = expand(s), *t = trim(x);
            if (*t) {
                if ((sep = strchr(t, ':')) != NULL)
                    rule_line(&rule, t, sep, file);
                else
                    fatal("missing separator%s", "");
            }
            free(x);
        }
        free(copy);
    }
    end_rule(&rule);
    if (depth)
        fatal("missing 'endif'%s", "");
    buf_free(&line);
    where_file = saved_file;
    where_line = saved_line;
}

static int read_makefile(const char *path, int optional)
{
    struct buf b = { NULL, 0, 0 };
    int fd = open(path, O_RDONLY);

    if (fd < 0)
        return !optional;
    if (read_all(fd, &b)) {
        warn_errno(path);
        exit(2);
    }
    close(fd);
    {                           /* every makefile read so far, the current one last */
        struct var *v = lookup("MAKEFILE_LIST");
        struct buf list = { NULL, 0, 0 };
        buf_puts(&list, v ? v->value : "");
        buf_addc(&list, ' ');
        buf_puts(&list, path);
        define_var("MAKEFILE_LIST", buf_str(&list), 1, O_FILE);
        buf_free(&list);
    }
    parse_text(buf_str(&b), xstrdup(path));
    buf_free(&b);
    return 0;
}

/* ---- updating ---- */

static int commands_run;

static struct vec what_if;      /* -W: files to take as just changed */

static int file_time(const char *name, long long *t)
{
    struct stat st;
    int i;
    if (stat(name, &st))
        return 0;
    *t = (long long)st.st_mtime;
    for (i = 0; i < what_if.n; i++)
        if (!strcmp(name, what_if.v[i]))
            *t = 0x7fffffffffffLL;
    return 1;
}

static int can_make(const char *name, int depth);

/* The implicit rule for a target: the one with the shortest stem whose
 * prerequisites exist or can be made. No rule appears twice in a chain: with
 * "%: %.c" a file that nothing makes would be looked for as x.c.c.c.c... */
static struct pattern *find_pattern(const char *name, struct buf *stem, int depth)
{
    struct pattern *p, *best = NULL;
    size_t best_len = 0;
    const char *slash = strrchr(name, '/');

    if (depth > 6)
        return NULL;
    for (p = patterns; p; p = p->next) {
        const char *s, *word = name;
        size_t len, dirlen = 0;
        int i, ok = 1;

        /* a pattern without a slash applies to the file name alone */
        if (!strchr(p->target, '/') && slash) {
            word = slash + 1;
            dirlen = (size_t)(word - name);
        }
        if (p->busy || !match_percent(p->target, word, &s, &len) || !len ||
            !p->recipe || !p->recipe->lines.n)
            continue;
        if (best && len + dirlen >= best_len)
            continue;
        p->busy = 1;
        for (i = 0; i < p->deps.n && ok; i++) {
            struct buf d = { NULL, 0, 0 };
            if (dirlen && strchr(p->deps.v[i], '%'))
                buf_add(&d, name, dirlen);
            subst_percent(&d, p->deps.v[i], s, len);
            ok = can_make(buf_str(&d), depth + 1);
            buf_free(&d);
        }
        p->busy = 0;
        if (ok) {
            best = p;
            best_len = len + dirlen;
            stem->n = 0;
            buf_add(stem, name, dirlen);
            buf_add(stem, s, len);
        }
    }
    return best;
}

static int can_make(const char *name, int depth)
{
    struct stat st;
    struct buf stem = { NULL, 0, 0 };
    int r;

    if (get_target(name, 0) || !stat(name, &st))
        return 1;
    r = find_pattern(name, &stem, depth) != NULL;
    buf_free(&stem);
    return r;
}

struct saved_var {
    struct saved_var *next;
    char *name, *value;
    int existed, simple, origin, exported;
};

static struct saved_var *push_specific(struct specific *s)
{
    struct saved_var *stack = NULL;

    for (; s; s = s->next) {
        struct var *v = lookup(s->name);
        struct saved_var *o = xmalloc(sizeof *o);
        o->name = s->name;
        o->existed = v != NULL;
        o->value = v ? xstrdup(v->value) : NULL;
        o->simple = v ? v->simple : 0;
        o->origin = v ? v->origin : O_DEFAULT;
        o->exported = v ? v->exported : 0;
        o->next = stack;
        stack = o;
        if (!v || v->origin < O_CMD)
            assign(s->name, s->value, s->op, O_FILE, 0);
    }
    return stack;
}

static void pop_specific(struct saved_var *o)
{
    while (o) {
        struct saved_var *next = o->next;
        struct var *v = lookup(o->name);
        if (v) {
            free(v->value);
            v->value = o->existed ? o->value : xstrdup("");
            v->simple = o->simple;
            v->origin = o->existed ? o->origin : O_DEFAULT;
            v->exported = o->exported;
        }
        free(o);
        o = next;
    }
}

/* Runs the recipe; returns 0 on success. */
static int run_recipe(struct recipe *r, const char *target, struct autos *a)
{
    int i, result = 0;
    struct autos *saved = autos;

    for (i = 0; i < r->lines.n && !result; i++) {
        char *text, *line, *next;

        autos = a;
        where_file = r->file;
        where_line = r->line;
        text = expand(r->lines.v[i]);
        autos = saved;
        /* a variable may hold several lines */
        for (line = text; line && !result; line = next) {
            int silent = opt_silent, ignore = opt_ignore, always = 0, status;
            const char *p;
            char *nl;
            for (nl = line; (nl = strchr(nl, '\n')) != NULL; nl++)
                if (nl == line || nl[-1] != '\\')
                    break;
            next = nl ? nl + 1 : NULL;
            if (nl)
                *nl = 0;
            for (p = line; *p == '@' || *p == '-' || *p == '+' || is_space((unsigned char)*p); p++) {
                if (*p == '@')
                    silent = 1;
                else if (*p == '-')
                    ignore = 1;
                else if (*p == '+')
                    always = 1;
            }
            if (!*p)
                continue;
            if (strstr(r->lines.v[i], "$(MAKE)") || strstr(r->lines.v[i], "${MAKE}"))
                always = 1;
            commands_run++;
            if (opt_dry || !silent)
                puts(p);
            if (opt_dry && !always)
                continue;
            status = run_shell(p, -1);
            if (status) {
                int code = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
                fflush(stdout);
                fprintf(stderr, "make: *** [%s:%d: %s] Error %d%s\n", r->file, r->line, target,
                        code, ignore ? " (ignored)" : "");
                if (!ignore)
                    result = 1;
            }
        }
        free(text);
    }
    return result;
}

/* Brings a target up to date; returns 0 on success. */
static int update(const char *name, const char *parent, int depth)
{
    struct target *t = get_target(name, 1);
    struct recipe *recipe = t->recipe;
    struct pattern *pat = NULL;
    struct vec deps = { NULL, 0, 0 }, order = { NULL, 0, 0 }, newer = { NULL, 0, 0 };
    struct buf stem = { NULL, 0, 0 };
    struct saved_var *saved;
    long long mine = 0, theirs;
    int exists, need, i, failed = 0, first_of_rule = 0;

    if (t->state == 2)
        return t->failed;
    if (t->state == 1) {
        warn("Circular %s <- %s dependency dropped.", parent ? parent : "?", name);
        return 0;
    }
    if (depth > 200)
        fatal("dependencies too deep at '%s'", name);
    t->state = 1;
    saved = push_specific(t->vars);
    if ((!recipe || !recipe->lines.n) && !t->phony) {
        pat = find_pattern(name, &stem, 0);
        if (pat) {
            const char *slash = strrchr(name, '/');
            size_t dirlen = !strchr(pat->target, '/') && slash ? (size_t)(slash + 1 - name) : 0;
            recipe = pat->recipe;
            for (i = 0; i < pat->deps.n + pat->order.n; i++) {
                int is_order = i >= pat->deps.n;
                const char *src = is_order ? pat->order.v[i - pat->deps.n] : pat->deps.v[i];
                struct buf d = { NULL, 0, 0 };
                if (dirlen && strchr(src, '%'))
                    buf_add(&d, name, dirlen);
                subst_percent(&d, src, stem.p + dirlen, stem.n - dirlen);
                vec_add(is_order ? &order : &deps, xstrdup(buf_str(&d)));
                buf_free(&d);
            }
            first_of_rule = 1;
        }
    }
    (void)first_of_rule;
    for (i = 0; i < t->deps.n; i++)
        vec_add(&deps, xstrdup(t->deps.v[i]));
    for (i = 0; i < t->order.n; i++)
        vec_add(&order, xstrdup(t->order.v[i]));

    for (i = 0; i < deps.n + order.n; i++) {
        const char *d = i < deps.n ? deps.v[i] : order.v[i - deps.n];
        if (update(d, name, depth + 1)) {
            failed = 1;
            if (!opt_keep)
                break;
        }
    }
    if (failed) {
        if (opt_keep)
            fprintf(stderr, "make: Target '%s' not remade because of errors.\n", name);
        goto done;
    }
    exists = file_time(name, &mine) && !t->phony;
    need = !exists || opt_always;
    for (i = 0; i < deps.n; i++) {
        struct target *d = get_target(deps.v[i], 0);
        int changed = d && (d->rebuilt || d->phony);
        if (!exists || changed || (file_time(deps.v[i], &theirs) && theirs > mine)) {
            vec_add(&newer, xstrdup(deps.v[i]));
            need = 1;
        }
    }
    if (!recipe || !recipe->lines.n) {
        if (!exists && !t->phony && !t->mentioned && !deps.n) {
            fflush(stdout);
            fprintf(stderr, "make: *** No rule to make target '%s'%s%s%s.%s\n", name,
                    parent ? ", needed by '" : "", parent ? parent : "", parent ? "'" : "",
                    opt_keep ? "" : "  Stop.");
            failed = 1;
        }
        /* a rule without commands: rebuilt if anything under it was */
        t->rebuilt = !failed && (need && (newer.n || !deps.n));
        if (exists && !newer.n)
            t->rebuilt = 0;
        goto done;
    }
    if (need) {
        struct autos a;
        a.target = name;
        a.first = deps.n ? deps.v[0] : NULL;
        a.stem = pat ? stem.p : t->stem;
        a.all = &deps;
        a.newer = &newer;
        a.order = &order;
        failed = run_recipe(recipe, name, &a);
        if (failed && delete_on_error && !t->phony && file_time(name, &theirs) && (!exists || theirs != mine)) {
            fprintf(stderr, "make: *** Deleting file '%s'\n", name);
            unlink(name);
        }
        t->rebuilt = 1;
    }
done:
    pop_specific(saved);
    vec_free(&deps);
    vec_free(&order);
    vec_free(&newer);
    buf_free(&stem);
    t->state = 2;
    t->failed = failed;
    return failed;
}

/* ---- main ---- */

static void builtin_rules(void)
{
    static const struct { const char *target, *dep, *cmd; } rules[] = {
        { "%.o", "%.c", "$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<" },
        { "%.o", "%.S", "$(CC) $(CPPFLAGS) $(ASFLAGS) -c -o $@ $<" },
        { "%.o", "%.s", "$(AS) $(ASFLAGS) -o $@ $<" },
        { "%", "%.o", "$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@" },
        { "%", "%.c", "$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@" },
    };
    static const struct { const char *name, *value; } defaults[] = {
        { "CC", "cc" }, { "AS", "as" }, { "AR", "ar" }, { "LD", "ld" }, { "RM", "rm -f" },
        { "ARFLAGS", "rv" }, { "SHELL", "/bin/sh" },
    };
    size_t i;

    for (i = 0; i < sizeof defaults / sizeof *defaults; i++)
        define_var(defaults[i].name, defaults[i].value, 0, O_DEFAULT);
    for (i = 0; i < sizeof rules / sizeof *rules; i++) {
        struct vec deps = { NULL, 0, 0 }, none = { NULL, 0, 0 };
        struct recipe *r = xmalloc(sizeof *r);
        memset(r, 0, sizeof *r);
        r->file = "<builtin>";
        vec_add(&deps, xstrdup(rules[i].dep));
        vec_add(&r->lines, xstrdup(rules[i].cmd));
        add_pattern(rules[i].target, &deps, &none, r, 1);
        vec_free(&deps);
    }
}

static int letter_option(char c)
{
    switch (c) {
    case 'B': opt_always = 1; break;
    case 'e': opt_env = 1; break;
    case 'i': opt_ignore = 1; break;
    case 'k': opt_keep = 1; break;
    case 'n': opt_dry = 1; break;
    case 's': opt_silent = 1; break;
    case 'S': opt_keep = 0; break;
    default: return 0;
    }
    return 1;
}

/* MAKEFLAGS as a parent make leaves it: option letters, then the variables of
 * its command line, with backslashes before blanks. */
static void inherit_flags(const char *s, struct vec *overrides)
{
    struct buf word = { NULL, 0, 0 };

    while (s && *s) {
        const char *w, *p;
        while (*s == ' ')
            s++;
        word.n = 0;
        for (; *s && *s != ' '; s++) {
            if (*s == '\\' && s[1])
                s++;
            buf_addc(&word, *s);
        }
        if (!word.n)
            continue;
        w = buf_str(&word);
        if (strchr(w, '=') && strncmp(w, "--", 2)) {
            vec_add(overrides, xstrdup(w));
        } else if (strncmp(w, "--", 2)) {
            for (p = w + (*w == '-'); *p && letter_option(*p); p++)
                ;
        }
    }
    buf_free(&word);
}

static int option_number(const char *s)
{
    return *s >= '0' && *s <= '9';
}

int main(int argc, char **argv, char **envp)
{
    struct vec goals = { NULL, 0, 0 }, files = { NULL, 0, 0 }, dirs = { NULL, 0, 0 },
               overrides = { NULL, 0, 0 };
    struct buf flags = { NULL, 0, 0 };
    int i, status = 0;
    char cwd[1024], num[32];
    struct var *v;
    const char *level;

    progname = "make";
    for (i = 0; envp[i]; i++) {
        const char *eq = strchr(envp[i], '=');
        if (eq) {
            char *n = xstrndup(envp[i], (size_t)(eq - envp[i]));
            if (strcmp(n, "SHELL") && strcmp(n, "MAKEFLAGS"))
                define_var(n, eq + 1, 0, O_ENV);
            free(n);
        }
    }
    level = getenv("MAKELEVEL");
    makelevel = level ? atoi(level) : 0;
    builtin_rules();
    inherit_flags(getenv("MAKEFLAGS"), &overrides);
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] == '-' && a[1]) {
            const char *o;
            if (!strncmp(a, "--", 2)) {
                if (!strcmp(a, "--no-print-directory"))
                    continue;
                if (!strcmp(a, "--"))
                    continue;
                usage("[-BeiknsS] [-C dir] [-f file] [-W file] [VAR=value...] [target...]");
            }
            for (o = a + 1; *o; o++) {
                if (*o == 'C' || *o == 'f' || *o == 'W') {
                    const char *arg = o[1] ? o + 1 : (i + 1 < argc ? argv[++i] : NULL);
                    if (!arg)
                        usage("[options] [target...]");
                    vec_add(*o == 'C' ? &dirs : *o == 'W' ? &what_if : &files, xstrdup(arg));
                    break;
                }
                if (letter_option(*o))
                    continue;
                switch (*o) {
                case 'w': break;
                case 'j':
                    if (option_number(o + 1))
                        o += strlen(o) - 1;
                    else if (!o[1] && i + 1 < argc && option_number(argv[i + 1]))
                        i++;
                    break;
                default:
                    usage("[-BeiknsS] [-C dir] [-f file] [-W file] [VAR=value...] [target...]");
                }
            }
        } else if (strchr(a, '=')) {
            vec_add(&overrides, xstrdup(a));
        } else {
            vec_add(&goals, xstrdup(a));
        }
    }
    for (i = 0; i < overrides.n; i++) {
        char *copy = xstrdup(overrides.v[i]), *name, *value, op;
        if (split_assignment(copy, &name, &op, &value))
            assign(name, value, op, O_CMD, 1);
        free(copy);
    }
    for (i = 0; i < dirs.n; i++)
        if (chdir(dirs.v[i])) {
            warn_errno(dirs.v[i]);
            return 2;
        }
    if (!getcwd(cwd, sizeof cwd))
        strcpy(cwd, ".");
    define_var("CURDIR", cwd, 1, O_FILE);
    {
        /* how sub-makes are started */
        const char *self = argc ? argv[0] : "make";
        char *full = strchr(self, '/') ? absolute(self) : xstrdup(self);
        define_var("MAKE", full, 1, O_DEFAULT);
        free(full);
    }
    sprintf(num, "%d", makelevel);
    define_var("MAKELEVEL", num, 1, O_ENV);
    if (opt_always)
        buf_addc(&flags, 'B');
    if (opt_env)
        buf_addc(&flags, 'e');
    if (opt_keep)
        buf_addc(&flags, 'k');
    if (opt_silent)
        buf_addc(&flags, 's');
    if (opt_dry)
        buf_addc(&flags, 'n');
    if (opt_ignore)
        buf_addc(&flags, 'i');
    for (i = 0; i < overrides.n; i++) {
        const char *p = overrides.v[i];
        buf_puts(&flags, i ? " " : " -- ");
        for (; *p; p++) {
            if (*p == ' ' || *p == '\\')
                buf_addc(&flags, '\\');
            buf_addc(&flags, *p);
        }
    }
    define_var("MAKEFLAGS", buf_str(&flags), 1, O_FILE);
    {
        struct buf list = { NULL, 0, 0 };
        for (i = 0; i < goals.n; i++) {
            if (i)
                buf_addc(&list, ' ');
            buf_puts(&list, goals.v[i]);
        }
        define_var("MAKECMDGOALS", buf_str(&list), 1, O_FILE);
        buf_free(&list);
    }
    setenv("MAKEFLAGS", buf_str(&flags), 1);
    {
        struct buf b = { NULL, 0, 0 };
        for (i = 0; i < overrides.n; i++) {
            if (i)
                buf_addc(&b, ' ');
            buf_puts(&b, overrides.v[i]);
        }
        define_var("MAKEOVERRIDES", buf_str(&b), 1, O_FILE);
        buf_free(&b);
    }
    if (files.n) {
        for (i = 0; i < files.n; i++)
            if (read_makefile(files.v[i], 0))
                die(2, "%s: No such file or directory", files.v[i]);
    } else if (read_makefile("GNUmakefile", 0) && read_makefile("makefile", 0) &&
               read_makefile("Makefile", 0)) {
        if (!goals.n)
            die(2, "*** No targets specified and no makefile found.  Stop.");
    }
    v = lookup(".DEFAULT_GOAL");
    if (!goals.n) {
        if (v && *v->value)
            vec_add(&goals, expand(v->value));
        else if (default_goal)
            vec_add(&goals, xstrdup(default_goal));
        else
            die(2, "*** No targets.  Stop.");
    }
    /* sub-makes find the level and the flags in the environment */
    sprintf(num, "%d", makelevel + 1);
    setenv("MAKELEVEL", num, 1);
    lookup("MAKELEVEL")->exported = 0;
    for (i = 0; i < goals.n; i++) {
        int before = commands_run;
        if (update(goals.v[i], NULL, 0)) {
            status = 2;
            if (!opt_keep)
                break;
        } else if (commands_run == before && !opt_silent) {
            struct target *t = get_target(goals.v[i], 0);
            if (t && (t->phony || !t->recipe))
                printf("make: Nothing to be done for '%s'.\n", goals.v[i]);
            else
                printf("make: '%s' is up to date.\n", goals.v[i]);
        }
    }
    return finish_output(status);
}
