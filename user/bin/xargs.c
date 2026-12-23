/* xargs [-0rt] [-n count] [-I string] [command [argument...]] */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "util.h"

static int zero, trace, status;

/* The next item of standard input; 0 at its end. */
static int item(struct buf *b, int whole_line)
{
    int c, quote = 0, got = 0;

    b->n = 0;
    buf_add(b, "", 0);
    if (zero) {
        while ((c = getchar()) != EOF && c) {
            buf_addc(b, c);
            got = 1;
        }
        return got || c != EOF;
    }
    while ((c = getchar()) != EOF && (c == ' ' || c == '\t' || c == '\n'))
        ;
    for (; c != EOF; c = getchar()) {
        if (quote) {
            if (c == quote)
                quote = 0;
            else
                buf_addc(b, c);
        } else if (c == '\'' || c == '"') {
            quote = c;
        } else if (c == '\\') {
            c = getchar();
            if (c != EOF)
                buf_addc(b, c);
        } else if (c == '\n' || (!whole_line && (c == ' ' || c == '\t'))) {
            break;
        } else {
            buf_addc(b, c);
        }
        got = 1;
    }
    if (quote)
        die(1, "unterminated quote");
    return got;
}

static void run(char **argv)
{
    pid_t pid;
    int st = 0, i;

    if (trace) {
        for (i = 0; argv[i]; i++)
            fprintf(stderr, "%s%s", i ? " " : "", argv[i]);
        fputc('\n', stderr);
    }
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        execvp(argv[0], argv);
        warn_errno(argv[0]);
        _exit(errno == ENOENT ? 127 : 126);
    }
    if (pid < 0)
        die(1, "cannot fork");
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
        ;
    if (WIFSIGNALED(st))
        exit(125);
    if (WEXITSTATUS(st) == 126 || WEXITSTATUS(st) == 127)
        exit(WEXITSTATUS(st));
    if (WEXITSTATUS(st) == 255)
        exit(124);
    if (WEXITSTATUS(st))
        status = 123;
}

int main(int argc, char **argv)
{
    static char *echo[] = { "echo" };
    int i = 1, ncmd, skip_empty = 0, ran = 0, k;
    long per = 0;
    const char *replace = NULL;
    char **cmd;
    struct buf b = { NULL, 0, 0 };
    struct vec v = { NULL, 0, 0 };

    progname = "xargs";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        if (!strcmp(argv[i], "-0"))
            zero = 1;
        else if (!strcmp(argv[i], "-r"))
            skip_empty = 1;
        else if (!strcmp(argv[i], "-t"))
            trace = 1;
        else if (argv[i][1] == 'n') {
            const char *a = argv[i][2] ? argv[i] + 2 : (i + 1 < argc ? argv[++i] : "");
            if (!parse_count(a, &per) || per < 1)
                usage("[-0rt] [-n count] [-I string] [command...]");
        } else if (argv[i][1] == 'I') {
            replace = argv[i][2] ? argv[i] + 2 : (i + 1 < argc ? argv[++i] : NULL);
            if (!replace || !*replace)
                usage("-I string command...");
        } else {
            usage("[-0rt] [-n count] [-I string] [command...]");
        }
    }
    cmd = i < argc ? argv + i : echo;
    ncmd = i < argc ? argc - i : 1;
    if (replace) {
        while (item(&b, 1)) {
            vec_free(&v);
            for (k = 0; k < ncmd; k++) {
                struct buf a = { NULL, 0, 0 };
                const char *s = cmd[k];
                while (*s) {
                    if (!strncmp(s, replace, strlen(replace))) {
                        buf_add(&a, b.p, b.n);
                        s += strlen(replace);
                    } else {
                        buf_addc(&a, *s++);
                    }
                }
                vec_add(&v, xstrdup(buf_str(&a)));
                buf_free(&a);
            }
            run(v.v);
        }
        return status;
    }
    for (;;) {
        int more;
        size_t size = 0;
        long n = 0;
        vec_free(&v);
        for (k = 0; k < ncmd; k++)
            vec_add(&v, xstrdup(cmd[k]));
        while ((more = item(&b, 0)) != 0) {
            vec_add(&v, xstrdup(b.p));
            size += b.n + 8;
            n++;
            if ((per && n == per) || size > 60000 || v.n > 1000)
                break;
        }
        if (n || (!ran && !skip_empty))
            run(v.v);
        ran = 1;
        if (!more)
            break;
    }
    return status;
}
