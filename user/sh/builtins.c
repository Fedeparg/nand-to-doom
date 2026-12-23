#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "escape.h"
#include "sh.h"

/* ---- aliases ---- */

struct alias {
    struct alias *next;
    char *name, *value;
};

static struct alias *aliases;

const char *alias_get(const char *name)
{
    struct alias *a;
    for (a = aliases; a; a = a->next)
        if (!strcmp(a->name, name))
            return a->value;
    return NULL;
}

const char *alias_name(int i)
{
    struct alias *a;
    for (a = aliases; a && i; a = a->next)
        i--;
    return a ? a->name : NULL;
}

static int alias_remove(const char *name)
{
    struct alias **p;
    for (p = &aliases; *p; p = &(*p)->next)
        if (!strcmp((*p)->name, name)) {
            struct alias *a = *p;
            *p = a->next;
            free(a->name);
            free(a->value);
            free(a);
            return 1;
        }
    return 0;
}

static int b_alias(int argc, char **argv)
{
    int i, status = 0;
    struct alias *a;

    if (argc == 1) {
        for (a = aliases; a; a = a->next)
            printf("%s='%s'\n", a->name, a->value);
        return 0;
    }
    for (i = 1; i < argc; i++) {
        const char *eq = strchr(argv[i], '=');
        if (eq && eq != argv[i]) {
            char *name = xstrndup(argv[i], (size_t)(eq - argv[i]));
            alias_remove(name);
            a = xmalloc(sizeof *a);
            a->name = name;
            a->value = xstrdup(eq + 1);
            a->next = aliases;
            aliases = a;
        } else if (alias_get(argv[i])) {
            printf("%s='%s'\n", argv[i], alias_get(argv[i]));
        } else {
            sh_error("alias: %s: not found", argv[i]);
            status = 1;
        }
    }
    return status;
}

static int b_unalias(int argc, char **argv)
{
    int i, status = 0;
    if (argc == 2 && !strcmp(argv[1], "-a")) {
        while (aliases)
            alias_remove(aliases->name);
        return 0;
    }
    for (i = 1; i < argc; i++)
        if (!alias_remove(argv[i]))
            status = 1;
    return status;
}

/* ---- local variables ---- */

struct local {
    struct local *next;
    char *name, *value;
    int depth;
};

static struct local *locals;
static int scope;

void local_push_scope(void) { scope++; }

void local_pop_scope(void)
{
    while (locals && locals->depth == scope) {
        struct local *l = locals;
        locals = l->next;
        if (l->value)
            var_set(l->name, l->value);
        else
            var_unset(l->name);
        free(l->name);
        free(l->value);
        free(l);
    }
    scope--;
}

static int b_local(int argc, char **argv)
{
    int i;

    if (!func_depth) {
        sh_error("local: not in a function");
        return 1;
    }
    for (i = 1; i < argc; i++) {
        const char *eq = strchr(argv[i], '=');
        char *name = xstrndup(argv[i], eq ? (size_t)(eq - argv[i]) : strlen(argv[i]));
        const char *old = var_get(name);
        struct local *l = xmalloc(sizeof *l);
        l->name = name;
        l->value = old ? xstrdup(old) : NULL;
        l->depth = scope;
        l->next = locals;
        locals = l;
        if (eq)
            var_set(name, eq + 1);
    }
    return 0;
}

/* ---- the rest ---- */

static int b_true(int argc, char **argv) { (void)argc; (void)argv; return 0; }
static int b_false(int argc, char **argv) { (void)argc; (void)argv; return 1; }

static int b_cd(int argc, char **argv)
{
    int i = 1, show = 0;
    const char *dir;
    char *old, buf[1024];

    if (i < argc && (!strcmp(argv[i], "--") || !strcmp(argv[i], "-P") || !strcmp(argv[i], "-L")))
        i++;
    if (i >= argc) {
        dir = var_get("HOME");
        if (!dir)
            return 0;
    } else if (!strcmp(argv[i], "-")) {
        dir = var_get("OLDPWD");
        if (!dir) {
            sh_error("cd: OLDPWD not set");
            return 1;
        }
        show = 1;
    } else {
        dir = argv[i];
    }
    old = var_get("PWD") ? xstrdup(var_get("PWD")) : NULL;
    if (chdir(dir)) {
        sh_error("cd: %s: %s", dir, strerror(errno));
        free(old);
        return 2;
    }
    if (old)
        var_set("OLDPWD", old);
    free(old);
    if (getcwd(buf, sizeof buf)) {
        var_set("PWD", buf);
        if (show)
            puts(buf);
    }
    return 0;
}

static int b_pwd(int argc, char **argv)
{
    char buf[1024];
    (void)argc;
    (void)argv;
    if (!getcwd(buf, sizeof buf)) {
        sh_error("pwd: %s", strerror(errno));
        return 1;
    }
    puts(buf);
    return 0;
}

static int b_export(int argc, char **argv)
{
    int i = 1, status = 0;

    if (argc == 1 || (argc == 2 && !strcmp(argv[1], "-p"))) {
        var_print(1);
        return 0;
    }
    for (; i < argc; i++) {
        const char *eq = strchr(argv[i], '=');
        char *name = xstrndup(argv[i], eq ? (size_t)(eq - argv[i]) : strlen(argv[i]));
        if (!is_name(name)) {
            sh_error("export: %s: bad variable name", argv[i]);
            status = 1;
        } else {
            if (eq)
                var_set(name, eq + 1);
            var_export(name);
        }
        free(name);
    }
    return status;
}

static int b_unset(int argc, char **argv)
{
    int i = 1, funcs = 0;

    if (i < argc && (!strcmp(argv[i], "-f") || !strcmp(argv[i], "-v")))
        funcs = argv[i++][1] == 'f';
    for (; i < argc; i++) {
        if (funcs)
            func_unset(argv[i]);
        else
            var_unset(argv[i]);
    }
    return 0;
}

static void set_params(int n, char **v)
{
    struct args a;
    int i;
    /* the previous vector may still be referenced by a caller: it is left alone */
    a.v = xmalloc((size_t)(n + 1) * sizeof *a.v);
    for (i = 0; i < n; i++)
        a.v[i] = xstrdup(v[i]);
    a.v[n] = NULL;
    a.n = n;
    sh.args = a;
}

static int option(int c, int on)
{
    switch (c) {
    case 'e': sh.errexit = on; break;
    case 'x': sh.xtrace = on; break;
    case 'u': sh.nounset = on; break;
    case 'f': sh.noglob = on; break;
    default:
        sh_error("set: -%c: unknown option", c);
        return 1;
    }
    return 0;
}

static int b_set(int argc, char **argv)
{
    int i;

    if (argc == 1) {
        var_print(0);
        return 0;
    }
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--")) {
            set_params(argc - i - 1, argv + i + 1);
            return 0;
        }
        if ((a[0] != '-' && a[0] != '+') || !a[1])
            break;
        if (a[1] == 'o') {
            if (i + 1 < argc) {
                const char *name = argv[++i];
                int c = !strcmp(name, "errexit") ? 'e' : !strcmp(name, "xtrace") ? 'x'
                        : !strcmp(name, "nounset") ? 'u' : !strcmp(name, "noglob") ? 'f' : '?';
                if (option(c, a[0] == '-'))
                    return 2;
            }
            continue;
        }
        for (a++; *a; a++)
            if (option(*a, argv[i][0] == '-'))
                return 2;
    }
    if (i < argc)
        set_params(argc - i, argv + i);
    return 0;
}

static int b_shift(int argc, char **argv)
{
    long n = 1;
    if (argc > 1 && (!parse_count(argv[1], &n) || n < 0))
        n = -1;
    if (n < 0 || n > sh.args.n) {
        sh_error("shift: can't shift that many");
        return 2;
    }
    sh.args.v += n;
    sh.args.n -= (int)n;
    return 0;
}

static int b_exit(int argc, char **argv)
{
    long n = sh.status;
    if (argc > 1 && !parse_count(argv[1], &n)) {
        sh_error("exit: %s: illegal number", argv[1]);
        n = 2;
    }
    sh_exit((int)n);
    return 0;
}

static int b_return(int argc, char **argv)
{
    long n = sh.status;
    if (argc > 1 && !parse_count(argv[1], &n))
        n = 2;
    flow = FLOW_RETURN;
    sh.status = (int)(n & 255);
    return sh.status;
}

static int b_loop(int argc, char **argv)     /* break and continue */
{
    long n = 1;
    if (argc > 1 && (!parse_count(argv[1], &n) || n < 1)) {
        sh_error("%s: bad count", argv[0]);
        return 2;
    }
    if (!loop_depth)
        return 0;
    flow = argv[0][0] == 'b' ? FLOW_BREAK : FLOW_CONTINUE;
    flow_count = n > loop_depth ? loop_depth : (int)n;
    return 0;
}

static int b_exec(int argc, char **argv)
{
    if (argc > 1) {
        fflush(stdout);
        if (sh.interactive) {
            signal(SIGINT, SIG_DFL);
            signal(SIGQUIT, SIG_DFL);
            signal(SIGTERM, SIG_DFL);
        }
        exec_program(argv + 1, var_environ());
    }
    return 0;
}

/* One byte at a time, so that what follows stays in the input. */
static int read_byte(void)
{
    unsigned char c;
    for (;;) {
        ssize_t r = read(0, &c, 1);
        if (r == 1)
            return c;
        if (r == 0 || errno != EINTR || got_int)
            return -1;
        run_pending_traps();
    }
}

static int b_read(int argc, char **argv)
{
    struct buf line = { NULL, 0, 0 }, mask = { NULL, 0, 0 };
    int i = 1, raw = 0, c, status = 0;
    const char *ifs = var_get("IFS"), *p;
    size_t pos = 0, n;

    if (!ifs)
        ifs = " \t\n";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "-r")) {
            raw = 1;
        } else if (!strcmp(argv[i], "-p") && i + 1 < argc) {
            fputs(argv[++i], stderr);
            fflush(stderr);
        } else {
            sh_error("read: %s: unknown option", argv[i]);
            return 2;
        }
    }
    for (;;) {
        int escaped = 0;
        c = read_byte();
        if (c < 0) {
            status = 1;
            break;
        }
        if (!raw && c == '\\') {
            c = read_byte();
            if (c < 0) {
                status = 1;
                break;
            }
            if (c == '\n')
                continue;
            escaped = 1;
        } else if (c == '\n') {
            break;
        }
        buf_addc(&line, c);
        buf_addc(&mask, escaped ? 'e' : 'n');
    }
    n = line.n;
    p = buf_str(&line);
#define SEP(k) (mask.p[k] == 'n' && p[k] && strchr(ifs, p[k]))
#define WS(k) (SEP(k) && (p[k] == ' ' || p[k] == '\t' || p[k] == '\n'))
    while (pos < n && WS(pos))
        pos++;
    if (i >= argc) {
        var_set("REPLY", p);
    }
    for (; i < argc; i++) {
        size_t start = pos, end;
        char *value;
        if (i == argc - 1) {
            end = n;
            while (end > start && WS(end - 1))
                end--;
            /* a single trailing delimiter is dropped */
            if (end > start && SEP(end - 1)) {
                size_t k;
                for (k = start; k + 1 < end && !SEP(k); k++)
                    ;
                if (k == end - 1)
                    end--;
            }
            pos = n;
        } else {
            while (pos < n && !SEP(pos))
                pos++;
            end = pos;
            while (pos < n && WS(pos))
                pos++;
            if (pos < n && SEP(pos) && !WS(pos)) {
                pos++;
                while (pos < n && WS(pos))
                    pos++;
            }
        }
        value = xstrndup(p + start, end - start);
        var_set(argv[i], value);
        free(value);
    }
#undef SEP
#undef WS
    buf_free(&line);
    buf_free(&mask);
    return status;
}

static int b_source(int argc, char **argv)
{
    struct args saved = sh.args;
    char *path = NULL;
    int status;

    if (argc < 2) {
        sh_error("%s: file name required", argv[0]);
        return 2;
    }
    if (!strchr(argv[1], '/')) {        /* looked up in PATH, then here */
        const char *dirs = var_get("PATH");
        while (dirs && *dirs && !path) {
            const char *end = strchr(dirs, ':');
            char *dir = xstrndup(dirs, end ? (size_t)(end - dirs) : strlen(dirs));
            char *full = path_join(dir, argv[1]);
            if (!access(full, R_OK))
                path = full;
            else
                free(full);
            free(dir);
            dirs = end ? end + 1 : "";
        }
    }
    if (!path)
        path = xstrdup(argv[1]);
    if (access(path, R_OK)) {
        sh_error("%s: %s: not found", argv[0], argv[1]);
        free(path);
        if (!sh.interactive)
            sh_exit(2);
        return 2;
    }
    if (argc > 2) {
        sh.args.v = argv + 2;
        sh.args.n = argc - 2;
    }
    func_depth++;
    status = run_file(path, 1);
    func_depth--;
    if (flow == FLOW_RETURN) {
        flow = FLOW_NONE;
        status = sh.status;
    }
    if (argc > 2)
        sh.args = saved;
    free(path);
    return status;
}

static int b_eval(int argc, char **argv)
{
    struct buf b = { NULL, 0, 0 };
    int i, status;

    for (i = 1; i < argc; i++) {
        if (i > 1)
            buf_addc(&b, ' ');
        buf_puts(&b, argv[i]);
    }
    sh.status = 0;
    status = run_string(buf_str(&b));
    buf_free(&b);
    return flow == FLOW_RETURN ? sh.status : status;
}

static int describe(const char *name, int brief)
{
    char *path;

    if (alias_get(name)) {
        if (brief)
            printf("alias %s='%s'\n", name, alias_get(name));
        else
            printf("%s is an alias for %s\n", name, alias_get(name));
    } else if (is_reserved(name)) {
        if (brief)
            puts(name);
        else
            printf("%s is a shell keyword\n", name);
    } else if (func_find(name)) {
        if (brief)
            puts(name);
        else
            printf("%s is a function\n", name);
    } else if (builtin_find(name)) {
        if (brief)
            puts(name);
        else
            printf("%s is a shell builtin\n", name);
    } else if ((path = path_search(name, NULL)) != NULL) {
        if (brief)
            puts(path);
        else
            printf("%s is %s\n", name, path);
        free(path);
    } else {
        if (!brief)
            printf("%s: not found\n", name);
        return 127;
    }
    return 0;
}

static int b_type(int argc, char **argv)
{
    int i, status = 0;
    for (i = 1; i < argc; i++)
        if (describe(argv[i], 0))
            status = 127;
    return status;
}

static int b_command(int argc, char **argv)
{
    int i = 1, status = 0;
    builtin_fn b;

    if (argc > 1 && (!strcmp(argv[1], "-v") || !strcmp(argv[1], "-V"))) {
        for (i = 2; i < argc; i++)
            if (describe(argv[i], argv[1][1] == 'v'))
                status = 127;
        return status;
    }
    if (argc < 2)
        return 0;
    b = builtin_find(argv[1]);
    if (b)
        return b(argc - 1, argv + 1);
    {
        char *line;
        struct buf text = { NULL, 0, 0 };
        /* run the program even if a function has its name */
        line = path_search(argv[1], NULL);
        if (!line) {
            sh_error("%s: not found", argv[1]);
            return 127;
        }
        buf_puts(&text, "exec");
        for (i = 1; i < argc; i++) {
            const char *a = i == 1 ? line : argv[i];
            buf_puts(&text, " '");
            for (; *a; a++) {
                if (*a == '\'')
                    buf_puts(&text, "'\\''");
                else
                    buf_addc(&text, *a);
            }
            buf_addc(&text, '\'');
        }
        buf_puts(&text, "\n");
        {
            struct buf sub = { NULL, 0, 0 };
            buf_addc(&sub, '(');
            buf_puts(&sub, buf_str(&text));
            buf_addc(&sub, ')');
            status = run_string(buf_str(&sub));
            buf_free(&sub);
        }
        buf_free(&text);
        free(line);
        return status;
    }
}

static int b_wait(int argc, char **argv)
{
    int i, status = 0;
    if (argc == 1)
        return wait_all();
    for (i = 1; i < argc; i++) {
        long pid = 0;
        if (!parse_count(argv[i], &pid)) {
            sh_error("wait: %s: not a process id", argv[i]);
            return 2;
        }
        status = bg_status((pid_t)pid);
    }
    return status;
}

static const struct { const char *name; int num; } signals[] = {
    { "EXIT", 0 }, { "HUP", SIGHUP }, { "INT", SIGINT }, { "QUIT", SIGQUIT },
    { "KILL", SIGKILL }, { "USR1", SIGUSR1 }, { "USR2", SIGUSR2 }, { "PIPE", SIGPIPE },
    { "ALRM", SIGALRM }, { "TERM", SIGTERM },
};

static int signal_number(const char *s)
{
    long n;
    size_t i;

    if (parse_count(s, &n))
        return n >= 0 && n < 32 ? (int)n : -1;
    if (!strncmp(s, "SIG", 3))
        s += 3;
    for (i = 0; i < sizeof signals / sizeof *signals; i++)
        if (!strcmp(s, signals[i].name))
            return signals[i].num;
    return -1;
}

static int b_trap(int argc, char **argv)
{
    int i = 1, status = 0;
    const char *action;
    long n;

    if (i < argc && !strcmp(argv[i], "--"))
        i++;
    if (i >= argc) {
        print_traps();
        return 0;
    }
    /* "trap INT" or "trap 2" resets; otherwise the first word is the action */
    if (argc - i == 1 || parse_count(argv[i], &n) || !strcmp(argv[i], "-"))
        action = NULL;
    else
        action = argv[i];
    if (action || !strcmp(argv[i], "-"))
        i++;
    for (; i < argc; i++) {
        int sig = signal_number(argv[i]);
        if (sig < 0) {
            sh_error("trap: %s: bad signal", argv[i]);
            status = 1;
        } else {
            set_trap(sig, action);
        }
    }
    return status;
}

static int b_kill(int argc, char **argv)
{
    int i = 1, sig = SIGTERM, status = 0;
    size_t k;

    if (i < argc && !strcmp(argv[i], "-l")) {
        for (k = 1; k < sizeof signals / sizeof *signals; k++)
            printf("%s\n", signals[k].name);
        return 0;
    }
    if (i < argc && !strcmp(argv[i], "-s") && i + 1 < argc) {
        sig = signal_number(argv[i + 1]);
        i += 2;
    } else if (i < argc && argv[i][0] == '-' && strcmp(argv[i], "--")) {
        sig = signal_number(argv[i] + 1);
        i++;
    }
    if (i < argc && !strcmp(argv[i], "--"))
        i++;
    if (sig < 0 || i >= argc) {
        sh_error("usage: kill [-signal] pid...");
        return 2;
    }
    for (; i < argc; i++) {
        char *end;
        long pid = strtol(argv[i], &end, 10);
        if (*end || end == argv[i] || kill((pid_t)pid, sig)) {
            sh_error("kill: %s: %s", argv[i], *end || end == argv[i] ? "not a process id" : strerror(errno));
            status = 1;
        }
    }
    return status;
}

static int b_history(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    history_print();
    return 0;
}

#define SPECIAL 1

static const struct {
    const char *name;
    builtin_fn fn;
    int special;        /* assignments before it persist; no function may hide it */
} builtins[] = {
    { ":", b_true, SPECIAL }, { ".", b_source, SPECIAL }, { "[", do_test, 0 },
    { "alias", b_alias, 0 }, { "break", b_loop, SPECIAL }, { "cd", b_cd, 0 },
    { "command", b_command, 0 }, { "continue", b_loop, SPECIAL }, { "echo", do_echo, 0 },
    { "eval", b_eval, SPECIAL }, { "exec", b_exec, SPECIAL }, { "exit", b_exit, SPECIAL },
    { "export", b_export, SPECIAL }, { "false", b_false, 0 }, { "history", b_history, 0 },
    { "kill", b_kill, 0 }, { "local", b_local, 0 }, { "printf", do_printf, 0 },
    { "pwd", b_pwd, 0 }, { "read", b_read, 0 }, { "return", b_return, SPECIAL },
    { "set", b_set, SPECIAL }, { "shift", b_shift, SPECIAL }, { "source", b_source, SPECIAL },
    { "test", do_test, 0 }, { "trap", b_trap, SPECIAL }, { "true", b_true, 0 },
    { "type", b_type, 0 }, { "unalias", b_unalias, 0 }, { "unset", b_unset, SPECIAL },
    { "wait", b_wait, 0 },
};

#define NBUILTIN ((int)(sizeof builtins / sizeof *builtins))

builtin_fn builtin_find(const char *name)
{
    int i;
    for (i = 0; i < NBUILTIN; i++)
        if (!strcmp(name, builtins[i].name))
            return builtins[i].fn;
    return NULL;
}

const char *builtin_name(int i) { return i >= 0 && i < NBUILTIN ? builtins[i].name : NULL; }

int builtin_is_special(const char *name)
{
    int i;
    for (i = 0; i < NBUILTIN; i++)
        if (!strcmp(name, builtins[i].name))
            return builtins[i].special;
    return 0;
}
