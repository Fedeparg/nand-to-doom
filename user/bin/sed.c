/* sed [-n] [-E] [-i] [-e script] [-f file] [script] [file...]
 * Commands: s y d D p P n N q a i c = l h H g G x b t : { } ! r w, with line,
 * regex, $ and range addresses. */
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "regex.h"
#include "util.h"

enum { A_NONE, A_LINE, A_LAST, A_RE };

struct addr {
    int type;
    unsigned long line;
    struct re *re;          /* NULL: the last one used */
};

struct cmd {
    struct addr a1, a2;
    int name, negate, active;
    struct re *re;          /* s */
    char *text;             /* a i c r w label, replacement */
    char ymap[256];
    int global, print;
    long nth;
    FILE *wfile;
    int jump;               /* b t: target; {: the matching } */
};

static struct cmd *cmds;
static int ncmds, ccmds;
static int ere, quiet, inplace;
static struct re *last_re;

static struct buf pattern, hold;
static unsigned long lineno;
static int is_last, substituted;
static struct vec appends;      /* 'a' text or "\1file" to read */

static char **files;
static int nfiles, file_index;
static FILE *in, *out;
static struct buf ahead;
static int have_ahead, status;

/* ---- script parsing ---- */

static const char *sp;

static void skip_blank(void)
{
    while (*sp == ' ' || *sp == '\t')
        sp++;
}

static struct re *compile(const char *src, int icase)
{
    const char *err = NULL;
    struct re *re;
    if (!*src)
        return NULL;
    re = re_compile(src, (ere ? RE_EXTENDED : 0) | (icase ? RE_ICASE : 0), &err);
    if (!re)
        die(1, "%s: %s", src, err);
    return re;
}

/* Text up to an unescaped delim; "\delim" loses the backslash. In a regex,
 * "\n" is a newline. */
static char *delimited(int delim, int regex)
{
    struct buf b = { NULL, 0, 0 };
    int in_class = 0;
    char *r;

    while (*sp && (*sp != delim || in_class)) {
        if (*sp == '\\' && sp[1]) {
            if (sp[1] == delim && !(regex && strchr(".*[]^$", delim))) {
                buf_addc(&b, delim);
            } else if (regex && sp[1] == 'n') {
                buf_addc(&b, '\n');
            } else {
                buf_addc(&b, '\\');
                buf_addc(&b, sp[1]);
            }
            sp += 2;
            continue;
        }
        if (regex && *sp == '[' && !in_class) {
            in_class = 1;
            buf_addc(&b, *sp++);
            if (*sp == '^')
                buf_addc(&b, *sp++);
            if (*sp == ']')
                buf_addc(&b, *sp++);
            continue;
        }
        if (in_class && *sp == '[' && strchr(":.=", sp[1])) {
            const char *q = strchr(sp + 2, ']');
            if (q) {
                buf_add(&b, sp, (size_t)(q + 1 - sp));
                sp = q + 1;
                continue;
            }
        }
        if (*sp == ']')
            in_class = 0;
        buf_addc(&b, *sp++);
    }
    if (*sp != delim)
        die(1, "unterminated expression");
    sp++;
    r = xstrdup(buf_str(&b));
    buf_free(&b);
    return r;
}

static int address(struct addr *a)
{
    skip_blank();
    if (isdigit((unsigned char)*sp)) {
        char *end;
        a->type = A_LINE;
        a->line = strtoul(sp, &end, 10);
        sp = end;
    } else if (*sp == '$') {
        a->type = A_LAST;
        sp++;
    } else if (*sp == '/' || *sp == '\\') {
        int delim, icase = 0;
        char *src;
        if (*sp == '\\')
            sp++;
        delim = *sp++;
        src = delimited(delim, 1);
        if (*sp == 'I') {
            icase = 1;
            sp++;
        }
        a->type = A_RE;
        a->re = compile(src, icase);
        free(src);
    } else {
        return 0;
    }
    return 1;
}

/* The argument of a, i and c, in the one-line or the backslash-newline form. */
static char *text_argument(void)
{
    struct buf b = { NULL, 0, 0 };
    char *r;

    skip_blank();
    if (*sp == '\\') {
        sp++;
        skip_blank();
        if (*sp == '\n') {
            sp++;
            skip_blank();
        }
    }
    while (*sp && *sp != '\n') {
        if (*sp == '\\' && sp[1])
            sp++;
        buf_addc(&b, *sp++);
    }
    r = xstrdup(buf_str(&b));
    buf_free(&b);
    return r;
}

static char *rest_of_line(int stop_semi)
{
    const char *start;
    size_t n;

    skip_blank();
    start = sp;
    while (*sp && *sp != '\n' && !(stop_semi && (*sp == ';' || *sp == '}')))
        sp++;
    n = (size_t)(sp - start);
    while (n && (start[n - 1] == ' ' || start[n - 1] == '\t'))
        n--;
    return xstrndup(start, n);
}

static void parse_script(const char *script)
{
    int open_stack[32], depth = 0, i, j;

    sp = script;
    for (;;) {
        struct cmd *c;
        while (*sp == ' ' || *sp == '\t' || *sp == '\n' || *sp == ';')
            sp++;
        if (!*sp)
            break;
        if (*sp == '#') {
            while (*sp && *sp != '\n')
                sp++;
            continue;
        }
        if (ncmds == ccmds) {
            ccmds = ccmds ? ccmds * 2 : 16;
            cmds = xrealloc(cmds, (size_t)ccmds * sizeof *cmds);
        }
        c = &cmds[ncmds];
        memset(c, 0, sizeof *c);
        c->jump = -1;
        if (address(&c->a1)) {
            skip_blank();
            if (*sp == ',') {
                sp++;
                if (!address(&c->a2))
                    die(1, "expected an address");
            }
        }
        skip_blank();
        while (*sp == '!') {
            c->negate = 1;
            sp++;
            skip_blank();
        }
        c->name = *sp ? *sp++ : 0;
        switch (c->name) {
        case '{':
            if (depth == 32)
                die(1, "too many {");
            open_stack[depth++] = ncmds;
            break;
        case '}':
            if (!depth)
                die(1, "unexpected }");
            cmds[open_stack[--depth]].jump = ncmds;
            break;
        case 'a': case 'i': case 'c':
            c->text = text_argument();
            break;
        case 'r':
            c->text = rest_of_line(0);
            break;
        case 'w':
            c->text = rest_of_line(0);
            c->wfile = fopen(c->text, "w");
            if (!c->wfile)
                die(1, "%s: cannot write", c->text);
            break;
        case 'b': case 't': case ':':
            c->text = rest_of_line(1);
            break;
        case 's': {
            int delim = *sp++, icase = 0;
            char *re_src, *repl;
            struct buf b = { NULL, 0, 0 };
            if (!delim || delim == '\n' || delim == '\\')
                die(1, "bad delimiter in s");
            re_src = delimited(delim, 1);
            /* the replacement keeps its escapes, except before the delimiter */
            while (*sp && *sp != delim) {
                if (*sp == '\\' && sp[1]) {
                    if (sp[1] != delim || delim == '&')
                        buf_addc(&b, '\\');
                    buf_addc(&b, sp[1]);
                    sp += 2;
                } else {
                    buf_addc(&b, *sp++);
                }
            }
            if (*sp++ != delim)
                die(1, "unterminated s");
            repl = xstrdup(buf_str(&b));
            buf_free(&b);
            for (;;) {
                if (*sp == 'g') {
                    c->global = 1;
                    sp++;
                } else if (*sp == 'p') {
                    c->print = 1;
                    sp++;
                } else if (*sp == 'i' || *sp == 'I') {
                    icase = 1;
                    sp++;
                } else if (isdigit((unsigned char)*sp)) {
                    char *end;
                    c->nth = strtol(sp, &end, 10);
                    sp = end;
                } else if (*sp == 'w') {
                    char *name;
                    sp++;
                    name = rest_of_line(0);
                    c->wfile = fopen(name, "w");
                    if (!c->wfile)
                        die(1, "%s: cannot write", name);
                    free(name);
                } else {
                    break;
                }
            }
            c->re = compile(re_src, icase);
            c->text = repl;
            free(re_src);
            break;
        }
        case 'y': {
            int delim = *sp++;
            char *from = delimited(delim, 0), *to = delimited(delim, 0);
            const char *f = from, *t = to;
            for (i = 0; i < 256; i++)
                c->ymap[i] = (char)i;
            while (*f && *t) {
                int a = (unsigned char)*f++, z = (unsigned char)*t++;
                if (a == '\\' && *f) {
                    a = (unsigned char)*f++;
                    if (a == 'n')
                        a = '\n';
                }
                if (z == '\\' && *t) {
                    z = (unsigned char)*t++;
                    if (z == 'n')
                        z = '\n';
                }
                c->ymap[a] = (char)z;
            }
            if (*f || *t)
                die(1, "y: strings have different lengths");
            free(from);
            free(to);
            break;
        }
        case 'd': case 'D': case 'p': case 'P': case 'n': case 'N': case 'q': case '=':
        case 'l': case 'h': case 'H': case 'g': case 'G': case 'x':
            break;
        default:
            die(1, "unknown command: %c", c->name ? c->name : ' ');
        }
        ncmds++;
        if (!strchr("{}aicrw:bts", c->name)) {
            skip_blank();
            if (*sp && *sp != ';' && *sp != '\n' && *sp != '}' && *sp != '#')
                die(1, "extra characters after command");
        }
    }
    if (depth)
        die(1, "unmatched {");
    for (i = 0; i < ncmds; i++) {
        if (cmds[i].name != 'b' && cmds[i].name != 't')
            continue;
        if (!*cmds[i].text) {
            cmds[i].jump = ncmds;
            continue;
        }
        for (j = 0; j < ncmds; j++)
            if (cmds[j].name == ':' && !strcmp(cmds[j].text, cmds[i].text))
                break;
        if (j == ncmds)
            die(1, "no label %s", cmds[i].text);
        cmds[i].jump = j;
    }
}

/* ---- execution ---- */

static int raw_line(struct buf *b)
{
    for (;;) {
        if (in && read_line(in, b, NULL))
            return 1;
        if (in) {
            close_input(in);
            in = NULL;
        }
        if (file_index >= nfiles || inplace)
            return 0;
        in = open_input(files[file_index++]);
        if (!in)
            status = 2;
    }
}

/* One line of lookahead, to know whether the current one is the last. */
static int next_line(struct buf *dest, int append)
{
    if (!have_ahead)
        return 0;
    if (!append)
        dest->n = 0;
    buf_add(dest, ahead.p, ahead.n);
    lineno++;
    have_ahead = raw_line(&ahead);
    is_last = !have_ahead;
    return 1;
}

static int matches_re(struct re *re, const char *s, size_t n, size_t from, size_t *m)
{
    if (re)
        last_re = re;
    else if (!last_re)
        die(1, "no previous regular expression");
    return re_search(last_re, s, n, from, 0, m);
}

static int matches(const struct addr *a)
{
    switch (a->type) {
    case A_LINE: return lineno == a->line;
    case A_LAST: return is_last;
    default: return matches_re(a->re, buf_str(&pattern), pattern.n, 0, NULL);
    }
}

static int selected(struct cmd *c, int *range_end)
{
    int r = 0;

    *range_end = 1;
    if (c->a1.type == A_NONE)
        r = 1;
    else if (c->a2.type == A_NONE)
        r = matches(&c->a1);
    else if (c->active) {
        r = 1;
        if (c->a2.type == A_LINE ? lineno >= c->a2.line : matches(&c->a2))
            c->active = 0;
        else
            *range_end = 0;
    } else if (matches(&c->a1)) {
        r = 1;
        if (c->a2.type != A_LINE || lineno < c->a2.line) {
            c->active = 1;
            *range_end = 0;
        }
    }
    return c->negate ? !r : r;
}

static void substitute(struct cmd *c)
{
    struct buf result = { NULL, 0, 0 };
    size_t m[2 * RE_NSUB], at = 0, copied = 0, last_end = RE_NONE;
    long hits = 0, want = c->nth ? c->nth : 1;
    int did = 0;

    buf_str(&pattern);
    while (at <= pattern.n && matches_re(c->re, pattern.p, pattern.n, at, m)) {
        size_t so = m[0], eo = m[1];
        /* an empty match right after a match does not count */
        if (so == eo && so == last_end) {
            at = so + 1;
            continue;
        }
        last_end = eo;
        hits++;
        if (hits >= want && (c->global || hits == want)) {
            const char *r = c->text;
            buf_add(&result, pattern.p + copied, so - copied);
            for (; *r; r++) {
                int g = -1;
                if (*r == '&') {
                    g = 0;
                } else if (*r == '\\' && r[1]) {
                    r++;
                    if (*r >= '0' && *r <= '9') {
                        g = *r - '0';
                    } else {
                        buf_addc(&result, *r == 'n' ? '\n' : *r == 't' ? '\t' : *r);
                        continue;
                    }
                }
                if (g < 0)
                    buf_addc(&result, *r);
                else if (m[2 * g] != RE_NONE)
                    buf_add(&result, pattern.p + m[2 * g], m[2 * g + 1] - m[2 * g]);
            }
            copied = eo;
            did = 1;
            if (!c->global)
                break;
        }
        at = eo > so ? eo : eo + 1;
    }
    if (did) {
        struct buf t;
        buf_add(&result, pattern.p + copied, pattern.n - copied);
        t = pattern;
        pattern = result;
        result = t;
        substituted = 1;
        if (c->print) {
            fwrite(buf_str(&pattern), 1, pattern.n, out);
            putc('\n', out);
        }
        if (c->wfile)
            fprintf(c->wfile, "%s\n", buf_str(&pattern));
    }
    buf_free(&result);
}

static void flush_appends(void)
{
    int i;
    for (i = 0; i < appends.n; i++) {
        if (appends.v[i][0] != 1) {
            fprintf(out, "%s\n", appends.v[i]);
        } else {
            FILE *f = fopen(appends.v[i] + 1, "r");
            int ch;
            if (f) {
                while ((ch = getc(f)) != EOF)
                    putc(ch, out);
                fclose(f);
            }
        }
    }
    vec_free(&appends);
}

static void print_pattern(void)
{
    fwrite(buf_str(&pattern), 1, pattern.n, out);
    putc('\n', out);
}

static void list_pattern(void)
{
    size_t i, col = 0;
    for (i = 0; i < pattern.n; i++) {
        unsigned char ch = (unsigned char)pattern.p[i];
        char b[8];
        const char *s = b;
        if (ch == '\\')
            s = "\\\\";
        else if (ch == '\n')
            s = "\\n";
        else if (ch == '\t')
            s = "\\t";
        else if (ch < 32 || ch >= 127)
            sprintf(b, "\\%03o", ch);
        else
            b[0] = (char)ch, b[1] = 0;
        if (col + strlen(s) > 69) {
            fputs("\\\n", out);
            col = 0;
        }
        fputs(s, out);
        col += strlen(s);
    }
    fputs("$\n", out);
}

/* Runs the script over the pattern space; returns 0 to quit. */
static int cycle(void)
{
    int pc = 0;

    while (pc < ncmds) {
        struct cmd *c = &cmds[pc];
        int range_end;

        if (!selected(c, &range_end)) {
            pc = c->name == '{' ? c->jump + 1 : pc + 1;
            continue;
        }
        pc++;
        switch (c->name) {
        case 's': substitute(c); break;
        case 'y': {
            size_t i;
            for (i = 0; i < pattern.n; i++)
                pattern.p[i] = c->ymap[(unsigned char)pattern.p[i]];
            break;
        }
        case 'd':
            return 1;
        case 'D': {
            char *nl = memchr(buf_str(&pattern), '\n', pattern.n);
            if (!nl)
                return 1;
            memmove(pattern.p, nl + 1, pattern.n - (size_t)(nl + 1 - pattern.p));
            pattern.n -= (size_t)(nl + 1 - pattern.p);
            pattern.p[pattern.n] = 0;
            flush_appends();
            pc = 0;
            continue;
        }
        case 'p': print_pattern(); break;
        case 'P': {
            char *nl = memchr(buf_str(&pattern), '\n', pattern.n);
            fwrite(pattern.p, 1, nl ? (size_t)(nl - pattern.p) : pattern.n, out);
            putc('\n', out);
            break;
        }
        case 'n':
            if (!have_ahead)
                goto end;
            if (!quiet)
                print_pattern();
            flush_appends();
            next_line(&pattern, 0);
            break;
        case 'N':
            if (!have_ahead) {
                if (!quiet)
                    print_pattern();
                return 0;
            }
            buf_addc(&pattern, '\n');
            next_line(&pattern, 1);
            break;
        case 'q':
            if (!quiet)
                print_pattern();
            return 0;
        case 'a': vec_add(&appends, xstrdup(c->text)); break;
        case 'r': {
            char *t = xmalloc(strlen(c->text) + 2);
            t[0] = 1;
            strcpy(t + 1, c->text);
            vec_add(&appends, t);
            break;
        }
        case 'i': fprintf(out, "%s\n", c->text); break;
        case 'c':
            if (c->negate || range_end)
                fprintf(out, "%s\n", c->text);
            return 1;
        case '=': fprintf(out, "%lu\n", lineno); break;
        case 'l': list_pattern(); break;
        case 'h':
            hold.n = 0;
            buf_add(&hold, buf_str(&pattern), pattern.n);
            break;
        case 'H':
            buf_addc(&hold, '\n');
            buf_add(&hold, buf_str(&pattern), pattern.n);
            break;
        case 'g':
            pattern.n = 0;
            buf_add(&pattern, buf_str(&hold), hold.n);
            break;
        case 'G':
            buf_addc(&pattern, '\n');
            buf_add(&pattern, buf_str(&hold), hold.n);
            break;
        case 'x': {
            struct buf t = pattern;
            pattern = hold;
            hold = t;
            buf_str(&pattern);
            break;
        }
        case 'w': fprintf(c->wfile, "%s\n", buf_str(&pattern)); break;
        case 'b': pc = c->jump; break;
        case 't':
            if (substituted) {
                substituted = 0;
                pc = c->jump;
            }
            break;
        default:
            break;
        }
    }
end:
    if (!quiet)
        print_pattern();
    return 1;
}

static void run(void)
{
    have_ahead = raw_line(&ahead);
    while (next_line(&pattern, 0)) {
        int go;
        substituted = 0;
        go = cycle();
        flush_appends();
        if (!go)
            break;
    }
}

int main(int argc, char **argv)
{
    int i = 1, have = 0;
    struct buf script = { NULL, 0, 0 };

    progname = "sed";
    out = stdout;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o = argv[i] + 1;
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (; *o; o++) {
            if (*o == 'n') {
                quiet = 1;
            } else if (*o == 'E' || *o == 'r') {
                ere = 1;
            } else if (*o == 'i') {
                inplace = 1;
            } else if (*o == 'e' || *o == 'f') {
                const char *arg = o[1] ? o + 1 : (i + 1 < argc ? argv[++i] : NULL);
                if (!arg)
                    usage("[-nEi] [-e script] [-f file] [script] [file...]");
                if (*o == 'e') {
                    buf_puts(&script, arg);
                } else {
                    FILE *f = open_input(arg);
                    int ch;
                    if (!f)
                        return 2;
                    while ((ch = getc(f)) != EOF)
                        buf_addc(&script, ch);
                    close_input(f);
                }
                buf_addc(&script, '\n');
                have = 1;
                break;
            } else {
                usage("[-nEi] [-e script] [-f file] [script] [file...]");
            }
        }
    }
    if (!have) {
        if (i >= argc)
            usage("[-nEi] script [file...]");
        buf_puts(&script, argv[i++]);
    }
    parse_script(buf_str(&script));
    files = argv + i;
    nfiles = argc - i;
    if (inplace) {
        int k;
        for (k = 0; k < nfiles; k++) {
            char *tmp = xmalloc(strlen(files[k]) + 8);
            sprintf(tmp, "%s.sed~", files[k]);
            in = open_input(files[k]);
            if (!in) {
                status = 2;
                continue;
            }
            out = fopen(tmp, "w");
            if (!out)
                die(2, "%s: cannot write", tmp);
            lineno = 0;
            run();
            if (in)
                close_input(in);
            in = NULL;
            if (fclose(out) || rename(tmp, files[k]))
                die(2, "%s: cannot replace", files[k]);
            free(tmp);
        }
        out = stdout;
    } else {
        static char *dash[] = { "-" };
        if (!nfiles) {
            files = dash;
            nfiles = 1;
        }
        run();
    }
    return finish_output(status);
}
