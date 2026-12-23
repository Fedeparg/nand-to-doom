/* Word expansion and arithmetic. */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "glob.h"
#include "sh.h"

#define F_QUOTED 1          /* from quotes: no splitting, no pattern meaning */
#define F_SPLIT 2           /* from an unquoted expansion: field splitting applies */

struct field {
    struct buf s, f;        /* characters and their flags */
    int exists;             /* something quoted: the field stays even if empty */
};

struct ctx {
    struct field *v;
    int n, cap;
    int split;              /* "$@" and unquoted parameters may make fields */
    int literal;            /* flags of plain characters */
    int value;              /* the value of an assignment: ~ also after ':' */
};

void sh_error(const char *fmt, ...)
{
    va_list ap;
    fflush(stdout);
    fprintf(stderr, "sh: ");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

static struct field *cur_field(struct ctx *c) { return &c->v[c->n - 1]; }

static void new_field(struct ctx *c)
{
    if (c->n == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 4;
        c->v = xrealloc(c->v, (size_t)c->cap * sizeof *c->v);
    }
    memset(&c->v[c->n++], 0, sizeof *c->v);
}

static void ctx_free(struct ctx *c)
{
    int i;
    for (i = 0; i < c->n; i++) {
        buf_free(&c->v[i].s);
        buf_free(&c->v[i].f);
    }
    free(c->v);
}

static void put(struct ctx *c, int ch, int flags)
{
    buf_addc(&cur_field(c)->s, ch);
    buf_addc(&cur_field(c)->f, flags + 'a');
}

static void put_str(struct ctx *c, const char *s, int quoted)
{
    for (; *s; s++)
        put(c, (unsigned char)*s, quoted ? F_QUOTED : F_SPLIT);
}

static const char *ifs(void)
{
    const char *v = var_get("IFS");
    return v ? v : " \t\n";
}

static void scan(struct ctx *c, const char *s, const char *end, int quoted, int heredoc);
static const char *tilde(struct ctx *c, const char *s);

/* $@ and $*. */
static void put_args(struct ctx *c, int star, int quoted)
{
    int i;

    for (i = 0; i < sh.args.n; i++) {
        if (i) {
            if (c->split && !(star && quoted))
                new_field(c);
            else {
                const char *sep = ifs();
                if (!star)
                    put(c, ' ', quoted ? F_QUOTED : F_SPLIT);
                else if (*sep)
                    put(c, (unsigned char)*sep, quoted ? F_QUOTED : F_SPLIT);
            }
        }
        put_str(c, sh.args.v[i], quoted);
        if (quoted)
            cur_field(c)->exists = 1;
    }
}

static int special_value(const char *name, char *num, const char **out)
{
    if (name[1] || !strchr("?$!#-0", name[0]))
        return 0;
    switch (name[0]) {
    case '?': sprintf(num, "%d", sh.status); break;
    case '$': sprintf(num, "%ld", (long)sh.pid); break;
    case '!':
        if (sh.bg_pid)
            sprintf(num, "%ld", (long)sh.bg_pid);
        else
            num[0] = 0;
        break;
    case '#': sprintf(num, "%d", sh.args.n); break;
    case '-':
        sprintf(num, "%s%s%s%s", sh.errexit ? "e" : "", sh.nounset ? "u" : "",
                sh.xtrace ? "x" : "", sh.interactive ? "i" : "");
        break;
    default:
        *out = sh.arg0;
        return 1;
    }
    *out = num;
    return 1;
}

/* The value of a parameter other than @ and *, NULL if unset. */
static const char *param_value(const char *name, char *num)
{
    const char *v;

    if (isdigit((unsigned char)name[0]) && strcmp(name, "0")) {
        long i = strtol(name, NULL, 10);
        return i >= 1 && i <= sh.args.n ? sh.args.v[i - 1] : NULL;
    }
    if (special_value(name, num, &v))
        return v;
    return var_get(name);
}

static char *expand_range(const char *s, const char *end, int pattern, int quoted);

/* Removes the shortest or longest prefix or suffix matching pattern. */
static char *trim(const char *value, const char *pattern, int suffix, int longest)
{
    size_t n = strlen(value), i, k;
    char *copy = xstrdup(value);

    for (k = 0; k <= n; k++) {
        i = longest ? n - k : k;       /* length of the piece removed */
        if (suffix) {
            if (pat_match(pattern, value + n - i, 0)) {
                copy[n - i] = 0;
                return copy;
            }
        } else {
            char save = copy[i];
            copy[i] = 0;
            if (pat_match(pattern, copy, 0)) {
                copy[i] = save;
                memmove(copy, copy + i, n - i + 1);
                return copy;
            }
            copy[i] = save;
        }
    }
    return copy;
}

/* Where the quotes, the braces or the substitution that p is in end: the
 * position of the closing character, or end. They nest: "${a-"${b-"x"}"}". */
static const char *close_brace(const char *p, const char *end, int quoted);

static const char *skip_dollar(const char *p, const char *end, int quoted)
{
    if (p + 1 < end && p[1] == '{')
        return close_brace(p + 2, end, quoted);
    if (p + 1 < end && p[1] == '(') {
        const char *q = parse_skip_subst(p + 2);
        if (q && q <= end)
            return q - 1;
    }
    return p;
}

static const char *close_backquote(const char *p, const char *end)
{
    while (p < end && *p != '`')
        p += *p == '\\' && p + 1 < end ? 2 : 1;
    return p;
}

static const char *close_dquote(const char *p, const char *end)
{
    for (; p < end && *p != '"'; p++) {
        if (*p == '\\' && p + 1 < end)
            p++;
        else if (*p == '$')
            p = skip_dollar(p, end, 1);
        else if (*p == '`')
            p = close_backquote(p + 1, end);
        if (p >= end)
            return end;
    }
    return p;
}

static const char *close_brace(const char *p, const char *end, int quoted)
{
    for (; p < end && *p != '}'; p++) {
        if (*p == '\\' && p + 1 < end) {
            p++;
        } else if (*p == '\'' && !quoted) {
            const char *q = memchr(p + 1, '\'', (size_t)(end - p - 1));
            if (q)
                p = q;
        } else if (*p == '"') {
            p = close_dquote(p + 1, end);
        } else if (*p == '$') {
            p = skip_dollar(p, end, quoted);
        } else if (*p == '`') {
            p = close_backquote(p + 1, end);
        }
        if (p >= end)
            return end;
    }
    return p;
}

/* The word of ${name-word} and ${name+word}: unquoted, all of it is split. */
static void scan_word(struct ctx *c, const char *s, const char *end, int quoted)
{
    int saved = c->literal;
    c->literal = F_SPLIT;
    scan(c, s, end, quoted, 0);
    c->literal = saved;
}

/* The inside of ${...}: [s, end). */
static void braced(struct ctx *c, const char *s, const char *end, int quoted)
{
    char name[256], num[32];
    const char *p = s, *value;
    size_t n = 0;
    int length = 0, colon = 0, op = 0, longest = 0;

    if (*p == '#' && p + 1 < end) {
        length = 1;
        p++;
    }
    if (p < end && (isalpha((unsigned char)*p) || *p == '_')) {
        while (p < end && (isalnum((unsigned char)*p) || *p == '_') && n < sizeof name - 1)
            name[n++] = *p++;
    } else if (p < end && isdigit((unsigned char)*p)) {
        while (p < end && isdigit((unsigned char)*p) && n < sizeof name - 1)
            name[n++] = *p++;
    } else if (p < end) {
        name[n++] = *p++;
    }
    name[n] = 0;
    if (p < end && *p == ':') {
        colon = 1;
        p++;
    }
    if (p < end) {
        op = *p++;
        if ((op == '#' || op == '%') && p < end && *p == op) {
            longest = 1;
            p++;
        }
    }
    if (!n || (op && !strchr(colon ? "-=?+" : "-=?+#%", op)) || (length && op)) {
        sh_error("bad substitution");
        sh.expand_error = 1;
        return;
    }
    if (!strcmp(name, "@") || !strcmp(name, "*")) {
        if (length) {
            sprintf(num, "%d", sh.args.n);
            put_str(c, num, quoted);
        } else if (!op || (op == '-' && sh.args.n) || op == '=' || op == '?') {
            put_args(c, name[0] == '*', quoted);
        } else if ((op == '-' && !sh.args.n) || (op == '+' && sh.args.n)) {
            scan_word(c, p, end, quoted);
        }
        return;
    }
    value = param_value(name, num);
    if (length) {
        if (!value && sh.nounset)
            goto unset;
        sprintf(num, "%lu", (unsigned long)(value ? strlen(value) : 0));
        put_str(c, num, quoted);
        return;
    }
    if (op == '-' || op == '=' || op == '?' || op == '+') {
        int missing = !value || (colon && !*value);
        if (op == '+') {
            if (!missing)
                scan_word(c, p, end, quoted);
            return;
        }
        if (missing) {
            if (op == '-') {
                scan_word(c, p, end, quoted);
            } else if (op == '=') {
                char *w = expand_range(p, end, 0, 0);
                if (is_name(name)) {
                    var_set(name, w);
                    put_str(c, w, quoted);
                } else {
                    sh_error("%s: cannot assign", name);
                    sh.expand_error = 1;
                }
                free(w);
            } else {
                char *w = expand_range(p, end, 0, 0);
                sh_error("%s: %s", name, *w ? w : "parameter not set");
                sh.expand_error = 1;
                free(w);
            }
            return;
        }
        put_str(c, value, quoted);
        return;
    }
    if (!value) {
        if (sh.nounset)
            goto unset;
        value = "";
    }
    if (op) {
        char *pat = expand_range(p, end, 1, 0);
        char *r = trim(value, pat, op == '%', longest);
        put_str(c, r, quoted);
        free(r);
        free(pat);
    } else {
        put_str(c, value, quoted);
    }
    return;
unset:
    sh_error("%s: parameter not set", name);
    sh.expand_error = 1;
}

/* s points after '$'; returns the new position. */
static const char *dollar(struct ctx *c, const char *s, const char *end, int quoted)
{
    char name[256], num[32];
    const char *value;
    size_t n = 0;

    if (s < end && *s == '{') {
        const char *p = close_brace(s + 1, end, quoted);
        braced(c, s + 1, p, quoted);
        return p < end ? p + 1 : end;
    }
    if (s < end && *s == '(') {
        const char *close = NULL;
        if (s + 1 < end && s[1] == '(') {
            const char *p = s + 1;
            int depth = 0;
            for (; p < end; p++) {
                if (*p == '(')
                    depth++;
                else if (*p == ')' && --depth == 0)
                    break;
            }
            if (p + 1 < end && p[1] == ')') {
                char *expr = expand_range(s + 2, p, 0, 0);
                int ok = 1;
                long long v = arith_eval(expr, &ok);
                if (!ok) {
                    sh_error("arithmetic: bad expression: %s", expr);
                    sh.expand_error = 1;
                }
                sprintf(num, "%lld", v);
                put_str(c, num, quoted);
                free(expr);
                return p + 2;
            }
        }
        close = parse_skip_subst(s + 1);
        if (close && close <= end) {
            char *text = xstrndup(s + 1, (size_t)(close - 1 - (s + 1)));
            char *out = command_substitution(text);
            put_str(c, out, quoted);
            free(out);
            free(text);
            return close;
        }
        put(c, '$', quoted ? F_QUOTED : 0);
        return s;
    }
    if (s < end && (isalpha((unsigned char)*s) || *s == '_')) {
        while (s < end && (isalnum((unsigned char)*s) || *s == '_') && n < sizeof name - 1)
            name[n++] = *s++;
    } else if (s < end && (isdigit((unsigned char)*s) || strchr("@*#?-$!", *s))) {
        name[n++] = *s++;
    } else {
        put(c, '$', quoted ? F_QUOTED : 0);
        return s;
    }
    name[n] = 0;
    if (!strcmp(name, "@") || !strcmp(name, "*")) {
        put_args(c, name[0] == '*', quoted);
        return s;
    }
    value = param_value(name, num);
    if (value) {
        put_str(c, value, quoted);
    } else if (sh.nounset && strcmp(name, "!")) {
        sh_error("%s: parameter not set", name);
        sh.expand_error = 1;
    }
    return s;
}

/* Expands [s, end) into the context. quoted: inside double quotes. */
static void scan(struct ctx *c, const char *s, const char *end, int quoted, int heredoc)
{
    while (s < end) {
        int ch = (unsigned char)*s++;

        if (ch == '\\') {
            if (s >= end) {
                put(c, '\\', F_QUOTED);
            } else if (*s == '\n') {
                s++;
            } else if (quoted && !strchr(heredoc ? "$`\\" : "$`\\\"", *s)) {
                put(c, '\\', F_QUOTED);
            } else {
                put(c, (unsigned char)*s++, F_QUOTED);
            }
        } else if (ch == '\'' && !quoted) {
            cur_field(c)->exists = 1;
            while (s < end && *s != '\'')
                put(c, (unsigned char)*s++, F_QUOTED);
            if (s < end)
                s++;
        } else if (ch == '"' && !heredoc) {
            const char *p = close_dquote(s, end);
            /* "$@" with no arguments must vanish, anything else stays */
            if (sh.args.n || !((p - s == 2 && !memcmp(s, "$@", 2)) || (p - s == 4 && !memcmp(s, "${@}", 4))))
                cur_field(c)->exists = 1;
            scan(c, s, p, 1, 0);
            s = p < end ? p + 1 : end;
        } else if (ch == '$') {
            s = dollar(c, s, end, quoted);
        } else if (ch == '`') {
            struct buf t = { NULL, 0, 0 };
            char *out;
            while (s < end && *s != '`') {
                if (*s == '\\' && s + 1 < end && strchr(quoted ? "$`\\\"" : "$`\\", s[1]))
                    s++;
                buf_addc(&t, *s++);
            }
            if (s < end)
                s++;
            out = command_substitution(buf_str(&t));
            put_str(c, out, quoted);
            free(out);
            buf_free(&t);
        } else {
            put(c, ch, quoted ? F_QUOTED : c->literal);
            if (ch == ':' && c->value && !quoted && !c->literal && s < end)
                s = tilde(c, s);
        }
    }
}

/* Leading ~ (and, in assignments, ~ after '=' or ':'). */
static const char *tilde(struct ctx *c, const char *s)
{
    const char *home;
    if (*s != '~' || (s[1] && s[1] != '/' && s[1] != ':'))
        return s;
    home = var_get("HOME");
    if (!home)
        return s;
    put_str(c, home, 1);
    return s + 1;
}

static void expand_into(struct ctx *c, const char *word)
{
    const char *s;

    new_field(c);
    s = tilde(c, word);
    if (s == word && !c->split && is_assignment(word)) {
        const char *eq = strchr(word, '=') + 1;
        scan(c, word, eq, 0, 0);
        s = tilde(c, eq);
        c->value = 1;
    }
    scan(c, s, s + strlen(s), 0, 0);
}

/* The field as a pattern: quoted characters are escaped. */
static char *field_pattern(const struct field *f, size_t from, size_t to)
{
    struct buf b = { NULL, 0, 0 };
    size_t i;
    char *r;

    for (i = from; i < to; i++) {
        if (((f->f.p[i] - 'a') & F_QUOTED) && strchr("*?[]\\-!^", f->s.p[i]))
            buf_addc(&b, '\\');
        buf_addc(&b, f->s.p[i]);
    }
    r = xstrdup(buf_str(&b));
    buf_free(&b);
    return r;
}

static void emit_field(const struct field *f, size_t from, size_t to, struct vec *out)
{
    if (!sh.noglob) {
        char *pat = field_pattern(f, from, to);
        int n = pat_has_magic(pat) ? glob_expand(pat, out) : 0;
        free(pat);
        if (n)
            return;
    }
    vec_add(out, xstrndup(to > from ? f->s.p + from : "", to - from));
}

static void split_field(const struct field *f, struct vec *out)
{
    const char *sep = ifs();
    size_t i = 0, n = f->s.n, start;
    int produced = 0;

#define IS_SEP(k) (((f->f.p[k] - 'a') & F_SPLIT) && f->s.p[k] && strchr(sep, f->s.p[k]))
#define IS_WS(k) (IS_SEP(k) && isspace((unsigned char)f->s.p[k]))
    while (i < n && IS_WS(i))
        i++;
    start = i;
    while (i < n) {
        if (!IS_SEP(i)) {
            i++;
            continue;
        }
        emit_field(f, start, i, out);
        produced = 1;
        while (i < n && IS_WS(i))
            i++;
        if (i < n && IS_SEP(i) && !IS_WS(i)) {
            i++;
            while (i < n && IS_WS(i))
                i++;
        }
        start = i;
    }
    if (start < n || (!produced && f->exists))
        emit_field(f, start, n, out);
#undef IS_SEP
#undef IS_WS
}

void expand_words(char *const *words, int count, struct vec *out)
{
    int w, i;

    for (w = 0; w < count; w++) {
        struct ctx c = { NULL, 0, 0, 1, 0, 0 };
        expand_into(&c, words[w]);
        for (i = 0; i < c.n; i++)
            split_field(&c.v[i], out);
        ctx_free(&c);
    }
}

static char *join(struct ctx *c, int pattern)
{
    struct buf b = { NULL, 0, 0 };
    char *r;
    int i;

    for (i = 0; i < c->n; i++) {
        if (i)
            buf_addc(&b, ' ');
        if (pattern) {
            char *p = field_pattern(&c->v[i], 0, c->v[i].s.n);
            buf_puts(&b, p);
            free(p);
        } else {
            buf_add(&b, c->v[i].s.p ? c->v[i].s.p : "", c->v[i].s.n);
        }
    }
    r = xstrdup(buf_str(&b));
    buf_free(&b);
    return r;
}

static char *expand_range(const char *s, const char *end, int pattern, int quoted)
{
    struct ctx c = { NULL, 0, 0, 0, 0, 0 };
    char *r;

    new_field(&c);
    scan(&c, s, end, quoted, 0);
    r = join(&c, pattern);
    ctx_free(&c);
    return r;
}

static char *expand_one(const char *word, int pattern)
{
    struct ctx c = { NULL, 0, 0, 0, 0, 0 };
    char *r;

    expand_into(&c, word);
    r = join(&c, pattern);
    ctx_free(&c);
    return r;
}

char *expand_single(const char *word) { return expand_one(word, 0); }
char *expand_pattern(const char *word) { return expand_one(word, 1); }

char *expand_heredoc(const char *body)
{
    struct ctx c = { NULL, 0, 0, 0, 0, 0 };
    char *r;

    new_field(&c);
    scan(&c, body, body + strlen(body), 1, 1);
    r = join(&c, 0);
    ctx_free(&c);
    return r;
}

/* ---- arithmetic ---- */

struct arith {
    const char *p;
    int ok;
    int skip;           /* inside an unevaluated branch */
};

static long long assignment(struct arith *a);

static void blank(struct arith *a)
{
    while (isspace((unsigned char)*a->p))
        a->p++;
}

static int eat(struct arith *a, const char *op)
{
    size_t n = strlen(op);
    blank(a);
    if (strncmp(a->p, op, n))
        return 0;
    /* do not split longer operators */
    if (n == 1 && strchr("<>&|=", *op) && a->p[1] == *op)
        return 0;
    if (n == 1 && strchr("+-*/%&^|<>!=", *op) && a->p[1] == '=')
        return 0;
    if (n == 2 && (op[0] == '<' || op[0] == '>') && op[1] == op[0] && a->p[2] == '=')
        return 0;
    a->p += n;
    return 1;
}

static long long primary(struct arith *a)
{
    long long v = 0;

    blank(a);
    if (*a->p == '(') {
        a->p++;
        v = assignment(a);
        while (eat(a, ","))
            v = assignment(a);
        if (!eat(a, ")"))
            a->ok = 0;
        return v;
    }
    if (isdigit((unsigned char)*a->p)) {
        char *end;
        v = (long long)strtoull(a->p, &end, 0);
        a->p = end;
        if (isalnum((unsigned char)*a->p) || *a->p == '_')
            a->ok = 0;
        return v;
    }
    if (isalpha((unsigned char)*a->p) || *a->p == '_') {
        char name[256];
        size_t n = 0;
        const char *s;
        while (isalnum((unsigned char)*a->p) || *a->p == '_') {
            if (n < sizeof name - 1)
                name[n++] = *a->p;
            a->p++;
        }
        name[n] = 0;
        s = var_get(name);
        if (s && *s) {
            char *end;
            v = strtoll(s, &end, 0);
            if (*end)
                a->ok = 0;
        } else if (!s && sh.nounset) {
            a->ok = 0;
        }
        return v;
    }
    a->ok = 0;
    return 0;
}

static long long unary(struct arith *a)
{
    blank(a);
    if (*a->p == '-') {
        a->p++;
        return (long long)(0u - (unsigned long long)unary(a));
    }
    if (*a->p == '+') {
        a->p++;
        return unary(a);
    }
    if (*a->p == '!' && a->p[1] != '=') {
        a->p++;
        return !unary(a);
    }
    if (*a->p == '~') {
        a->p++;
        return ~unary(a);
    }
    return primary(a);
}

static const struct { const char *op; int level; } binops[] = {
    { "||", 1 }, { "&&", 2 }, { "==", 6 }, { "!=", 6 }, { "<=", 7 }, { ">=", 7 },
    { "<<", 8 }, { ">>", 8 }, { "|", 3 }, { "^", 4 }, { "&", 5 }, { "<", 7 }, { ">", 7 },
    { "+", 9 }, { "-", 9 }, { "*", 10 }, { "/", 10 }, { "%", 10 },
};

static long long apply(struct arith *a, const char *op, long long x, long long y)
{
    unsigned long long ux = (unsigned long long)x, uy = (unsigned long long)y;

    switch (op[0]) {
    case '+': return (long long)(ux + uy);
    case '-': return (long long)(ux - uy);
    case '*': return (long long)(ux * uy);
    case '/':
    case '%':
        if (!y) {
            if (!a->skip)
                a->ok = 0;
            return 0;
        }
        if (y == -1)
            return op[0] == '/' ? (long long)(0u - ux) : 0;
        return op[0] == '/' ? x / y : x % y;
    case '<':
        if (op[1] == '<')
            return (long long)(ux << (uy & 63));
        return op[1] == '=' ? x <= y : x < y;
    case '>':
        if (op[1] == '>')
            return x >> (uy & 63);
        return op[1] == '=' ? x >= y : x > y;
    case '=': return x == y;
    case '!': return x != y;
    case '&': return op[1] ? (x && y) : (x & y);
    case '^': return x ^ y;
    default: return op[1] ? (x || y) : (x | y);
    }
}

static long long binary(struct arith *a, int min)
{
    long long v = unary(a);

    for (;;) {
        size_t i;
        for (i = 0; i < sizeof binops / sizeof *binops; i++)
            if (binops[i].level >= min && eat(a, binops[i].op))
                break;
        if (i == sizeof binops / sizeof *binops || !a->ok)
            return v;
        {
            int dead = (binops[i].level == 1 && v) || (binops[i].level == 2 && !v);
            long long y;
            a->skip += dead;
            y = binary(a, binops[i].level + 1);
            a->skip -= dead;
            v = apply(a, binops[i].op, v, y);
        }
    }
}

static long long conditional(struct arith *a)
{
    long long v = binary(a, 1), x, y;

    if (!eat(a, "?"))
        return v;
    a->skip += !v;
    x = assignment(a);
    a->skip -= !v;
    if (!eat(a, ":"))
        a->ok = 0;
    a->skip += v != 0;
    y = conditional(a);
    a->skip -= v != 0;
    return v ? x : y;
}

static long long assignment(struct arith *a)
{
    static const char *const ops[] = { "=", "+=", "-=", "*=", "/=", "%=", "<<=", ">>=", "&=", "^=", "|=" };
    const char *start, *p;
    char name[256], num[32];
    size_t n = 0, i;

    blank(a);
    start = p = a->p;
    if (isalpha((unsigned char)*p) || *p == '_') {
        while (isalnum((unsigned char)*p) || *p == '_') {
            if (n < sizeof name - 1)
                name[n++] = *p;
            p++;
        }
        name[n] = 0;
        while (isspace((unsigned char)*p))
            p++;
        for (i = 0; i < sizeof ops / sizeof *ops; i++) {
            size_t len = strlen(ops[i]);
            if (!strncmp(p, ops[i], len) && !(i == 0 && p[1] == '=')) {
                long long v;
                a->p = p + len;
                v = assignment(a);
                if (i) {
                    const char *old = var_get(name);
                    char op[3];
                    op[0] = ops[i][0];
                    op[1] = len == 3 ? ops[i][1] : 0;
                    op[2] = 0;
                    v = apply(a, op, old ? strtoll(old, NULL, 0) : 0, v);
                }
                if (a->ok && !a->skip) {
                    sprintf(num, "%lld", v);
                    var_set(name, num);
                }
                return v;
            }
        }
    }
    a->p = start;
    return conditional(a);
}

long long arith_eval(const char *expr, int *ok)
{
    struct arith a;
    long long v = 0;

    a.p = expr;
    a.ok = 1;
    a.skip = 0;
    blank(&a);
    if (*a.p) {
        v = assignment(&a);
        while (eat(&a, ","))
            v = assignment(&a);
        blank(&a);
        if (*a.p)
            a.ok = 0;
    }
    *ok = a.ok;
    return v;
}
