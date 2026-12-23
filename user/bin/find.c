/* find [path...] [expression]
 * -name -iname -path -type -newer -size -maxdepth -mindepth -empty -print
 * -print0 -prune -delete -exec ... {} ; | +  ( ) ! -a -o */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <ctype.h>
#include <unistd.h>

#include "fsutil.h"
#include "glob.h"
#include "util.h"

enum { E_AND, E_OR, E_NOT, E_NAME, E_INAME, E_PATH, E_TYPE, E_NEWER, E_SIZE, E_EMPTY,
       E_PRINT, E_PRINT0, E_PRUNE, E_DELETE, E_EXEC, E_TRUE };

struct expr {
    int op;
    struct expr *l, *r;
    const char *arg;
    long long num;
    int sign;
    char **argv;
    int argc, batch;
    struct vec files;
};

static char **args;
static int nargs, pos, maxdepth = 1000000, mindepth, have_action, status, pruned;
static struct expr *batches[16];
static int nbatches;

static struct expr *make(int op, struct expr *l, struct expr *r)
{
    struct expr *e = xmalloc(sizeof *e);
    memset(e, 0, sizeof *e);
    e->op = op;
    e->l = l;
    e->r = r;
    return e;
}

static struct expr *parse_or(void);

static const char *operand(void)
{
    if (pos >= nargs)
        die(1, "%s: missing argument", args[pos - 1]);
    return args[pos++];
}

static struct expr *primary(void)
{
    const char *a = operand();
    struct expr *e;

    if (!strcmp(a, "(")) {
        e = parse_or();
        if (pos >= nargs || strcmp(args[pos++], ")"))
            die(1, "missing )");
        return e;
    }
    if (!strcmp(a, "!") || !strcmp(a, "-not"))
        return make(E_NOT, primary(), NULL);
    e = make(E_TRUE, NULL, NULL);
    if (!strcmp(a, "-name")) {
        e->op = E_NAME;
        e->arg = operand();
    } else if (!strcmp(a, "-iname")) {
        e->op = E_INAME;
        e->arg = operand();
    } else if (!strcmp(a, "-path")) {
        e->op = E_PATH;
        e->arg = operand();
    } else if (!strcmp(a, "-type")) {
        e->op = E_TYPE;
        e->arg = operand();
    } else if (!strcmp(a, "-newer")) {
        struct stat st;
        const char *f = operand();
        e->op = E_NEWER;
        if (stat(f, &st))
            die(1, "%s: cannot stat", f);
        e->num = (long long)st.st_mtime;
    } else if (!strcmp(a, "-size")) {
        const char *s = operand();
        char *end;
        e->op = E_SIZE;
        e->sign = *s == '+' ? 1 : *s == '-' ? -1 : 0;
        e->num = strtol(e->sign ? s + 1 : s, &end, 10);
        e->argc = *end == 'c' ? 1 : *end == 'k' ? 1024 : *end == 'M' ? 1048576 : 512;
    } else if (!strcmp(a, "-empty")) {
        e->op = E_EMPTY;
    } else if (!strcmp(a, "-maxdepth")) {
        maxdepth = atoi(operand());
    } else if (!strcmp(a, "-mindepth")) {
        mindepth = atoi(operand());
    } else if (!strcmp(a, "-print")) {
        e->op = E_PRINT;
        have_action = 1;
    } else if (!strcmp(a, "-print0")) {
        e->op = E_PRINT0;
        have_action = 1;
    } else if (!strcmp(a, "-prune")) {
        e->op = E_PRUNE;
    } else if (!strcmp(a, "-delete")) {
        e->op = E_DELETE;
        have_action = 1;
    } else if (!strcmp(a, "-exec")) {
        e->op = E_EXEC;
        have_action = 1;
        e->argv = args + pos;
        while (pos < nargs && strcmp(args[pos], ";") &&
               !(!strcmp(args[pos], "+") && e->argc && !strcmp(args[pos - 1], "{}"))) {
            pos++;
            e->argc++;
        }
        if (pos >= nargs || !e->argc)
            die(1, "-exec: missing ; or +");
        e->batch = !strcmp(args[pos++], "+");
        if (e->batch && nbatches < 16)
            batches[nbatches++] = e;
    } else {
        die(1, "%s: unknown primary", a);
    }
    return e;
}

static struct expr *parse_and(void)
{
    struct expr *e = primary();
    while (pos < nargs && strcmp(args[pos], "-o") && strcmp(args[pos], ")")) {
        if (!strcmp(args[pos], "-a"))
            pos++;
        e = make(E_AND, e, primary());
    }
    return e;
}

static struct expr *parse_or(void)
{
    struct expr *e = parse_and();
    while (pos < nargs && !strcmp(args[pos], "-o")) {
        pos++;
        e = make(E_OR, e, parse_and());
    }
    return e;
}

static int run_command(char **argv)
{
    pid_t pid;
    int st = 0;

    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        execvp(argv[0], argv);
        warn_errno(argv[0]);
        _exit(127);
    }
    if (pid < 0 || waitpid(pid, &st, 0) != pid)
        return 0;
    return WIFEXITED(st) && !WEXITSTATUS(st);
}

/* {} is replaced wherever it appears in an argument. */
static char *replace(const char *arg, const char *path)
{
    struct buf b = { NULL, 0, 0 };
    char *r;
    while (*arg) {
        if (arg[0] == '{' && arg[1] == '}') {
            buf_puts(&b, path);
            arg += 2;
        } else {
            buf_addc(&b, *arg++);
        }
    }
    r = xstrdup(buf_str(&b));
    buf_free(&b);
    return r;
}

static void flush_batch(struct expr *e)
{
    struct vec v = { NULL, 0, 0 };
    int i;

    if (!e->files.n)
        return;
    for (i = 0; i < e->argc - 1; i++)
        vec_add(&v, xstrdup(e->argv[i]));
    for (i = 0; i < e->files.n; i++)
        vec_add(&v, xstrdup(e->files.v[i]));
    if (!run_command(v.v))
        status = 1;
    vec_free(&v);
    vec_free(&e->files);
}

static int eval(struct expr *e, const char *path, const struct stat *st)
{
    switch (e->op) {
    case E_AND: return eval(e->l, path, st) && eval(e->r, path, st);
    case E_OR: return eval(e->l, path, st) || eval(e->r, path, st);
    case E_NOT: return !eval(e->l, path, st);
    case E_NAME: {
        char *n = path_last(path);
        int r = pat_match(e->arg, n, 0);
        free(n);
        return r;
    }
    case E_INAME: {
        char *p = xstrdup(e->arg), *n = path_last(path), *s;
        int r;
        for (s = p; *s; s++)
            *s = (char)tolower((unsigned char)*s);
        for (s = n; *s; s++)
            *s = (char)tolower((unsigned char)*s);
        r = pat_match(p, n, 0);
        free(p);
        free(n);
        return r;
    }
    case E_PATH: return pat_match(e->arg, path, 0);
    case E_TYPE:
        return e->arg[0] == 'd' ? S_ISDIR(st->st_mode) : e->arg[0] == 'f' ? S_ISREG(st->st_mode)
               : e->arg[0] == 'c' ? S_ISCHR(st->st_mode) : e->arg[0] == 'b' ? S_ISBLK(st->st_mode)
               : e->arg[0] == 'p' ? S_ISFIFO(st->st_mode) : 0;
    case E_NEWER: return (long long)st->st_mtime > e->num;
    case E_SIZE: {
        long long units = ((long long)st->st_size + e->argc - 1) / e->argc;
        return e->sign > 0 ? units > e->num : e->sign < 0 ? units < e->num : units == e->num;
    }
    case E_EMPTY: {
        struct vec v = { NULL, 0, 0 };
        int r;
        if (S_ISREG(st->st_mode))
            return st->st_size == 0;
        if (!S_ISDIR(st->st_mode) || list_names(path, &v))
            return 0;
        r = v.n == 0;
        vec_free(&v);
        return r;
    }
    case E_PRINT: puts(path); return 1;
    case E_PRINT0:
        fputs(path, stdout);
        putchar(0);
        return 1;
    case E_PRUNE: pruned = 1; return 1;
    case E_DELETE:
        if (S_ISDIR(st->st_mode) ? rmdir(path) : unlink(path)) {
            warn_errno(path);
            status = 1;
            return 0;
        }
        return 1;
    case E_EXEC:
        if (e->batch) {
            vec_add(&e->files, xstrdup(path));
            if (e->files.n >= 200)
                flush_batch(e);
            return 1;
        } else {
            struct vec v = { NULL, 0, 0 };
            int i, r;
            for (i = 0; i < e->argc; i++)
                vec_add(&v, replace(e->argv[i], path));
            r = run_command(v.v);
            vec_free(&v);
            return r;
        }
    default: return 1;
    }
}

static int has_delete(const struct expr *e)
{
    return e && (e->op == E_DELETE || has_delete(e->l) || has_delete(e->r));
}

static void walk(struct expr *e, const char *path, int depth, int postorder)
{
    struct stat st;

    if (stat(path, &st)) {
        warn_errno(path);
        status = 1;
        return;
    }
    pruned = 0;
    if (!postorder && depth >= mindepth && !eval(e, path, &st)) {
        /* nothing to do */
    }
    if (S_ISDIR(st.st_mode) && depth < maxdepth && (postorder || !pruned)) {
        struct vec names = { NULL, 0, 0 };
        int i;
        if (list_names(path, &names)) {
            warn_errno(path);
            status = 1;
        }
        for (i = 0; i < names.n; i++) {
            char *p = path_join(path, names.v[i]);
            walk(e, p, depth + 1, postorder);
            free(p);
        }
        vec_free(&names);
    }
    if (postorder && depth >= mindepth)
        eval(e, path, &st);
}

int main(int argc, char **argv)
{
    int first = 1, i;
    struct expr *e;

    progname = "find";
    while (first < argc && argv[first][0] != '-' && strcmp(argv[first], "(") && strcmp(argv[first], "!"))
        first++;
    args = argv + first;
    nargs = argc - first;
    e = nargs ? parse_or() : make(E_TRUE, NULL, NULL);
    if (pos < nargs)
        die(1, "%s: unexpected", args[pos]);
    if (!have_action)
        e = make(E_AND, e, make(E_PRINT, NULL, NULL));
    if (first == 1)
        walk(e, ".", 0, has_delete(e));
    for (i = 1; i < first; i++)
        walk(e, argv[i], 0, has_delete(e));
    for (i = 0; i < nbatches; i++)
        flush_batch(batches[i]);
    return finish_output(status);
}
