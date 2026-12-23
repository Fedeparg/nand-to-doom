/* sh: a POSIX-flavoured shell.
 *   sh [-eux] [-il] [-c command [name [arg...]] | -s [arg...] | file [arg...]] */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "sh.h"

/* PS1 and PS2 undergo parameter expansion; \w and \$ are understood too. */
static char *prompt(const char *name, const char *fallback)
{
    const char *raw = var_get(name);
    struct buf b = { NULL, 0, 0 };
    char *expanded, *r;
    int status = sh.status;

    if (!raw)
        raw = fallback;
    for (; *raw; raw++) {
        if (raw[0] == '\\' && raw[1] == 'w') {
            buf_puts(&b, "$PWD");
            raw++;
        } else if (raw[0] == '\\' && raw[1] == '$') {
            buf_puts(&b, "\\$");
            raw++;
        } else {
            buf_addc(&b, *raw);
        }
    }
    expanded = expand_heredoc(buf_str(&b));
    r = expanded;
    buf_free(&b);
    sh.status = status;
    sh.expand_error = 0;
    return r;
}

static void interact(void)
{
    struct buf text = { NULL, 0, 0 };

    for (;;) {
        int interrupted, r = PARSE_EOF;
        struct source *src;
        char *ps, *line;

        run_pending_traps();
        got_int = 0;
        flow = FLOW_NONE;
        ps = text.n ? prompt("PS2", "> ") : prompt("PS1", "$ ");
        fflush(stdout);
        line = edit_line(ps, &interrupted);
        free(ps);
        if (!line) {
            if (text.n) {
                sh_error("syntax error: unexpected end of file");
                text.n = 0;
                continue;
            }
            break;
        }
        if (interrupted) {
            free(line);
            text.n = 0;
            sh.status = 130;
            continue;
        }
        history_add(line);
        buf_puts(&text, line);
        buf_addc(&text, '\n');
        free(line);
        /* is the input complete? Parse it all before running any of it. */
        src = source_new(buf_str(&text));
        for (;;) {
            struct node *n;
            r = parse_command(src, &n);
            node_free(n);
            if (r != PARSE_OK)
                break;
        }
        if (r == PARSE_ERROR) {
            sh_error("%s", parse_error(src));
            sh.status = 2;
            text.n = 0;
        }
        source_free(src);
        if (r != PARSE_EOF)
            continue;
        run_string(buf_str(&text));
        text.n = 0;
    }
    buf_free(&text);
}

/* Commands from a pipe or file on standard input: read no further than needed. */
static void run_stdin(void)
{
    struct buf text = { NULL, 0, 0 };
    int eof = 0;

    while (!eof && !flow) {
        unsigned char c;
        ssize_t n = read(0, &c, 1);
        struct source *src;
        int r;

        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            eof = 1;
        else
            buf_addc(&text, c);
        if ((!eof && c != '\n') || !text.n)
            continue;
        src = source_new(buf_str(&text));
        for (;;) {
            struct node *node;
            r = parse_command(src, &node);
            node_free(node);
            if (r != PARSE_OK)
                break;
        }
        source_free(src);
        if (r == PARSE_MORE && !eof)
            continue;
        run_string(buf_str(&text));
        text.n = 0;
    }
    buf_free(&text);
}

int main(int argc, char **argv, char **envp)
{
    const char *command = NULL, *script = NULL;
    int i = 1, from_stdin = 0, force_i = 0, login = argv[0] && argv[0][0] == '-';
    char cwd[1024];

    progname = "sh";
    sh.pid = getpid();
    sh.arg0 = argc ? argv[0] : "sh";
    var_import(envp);
    parse_alias_lookup = alias_get;
    for (; i < argc && (argv[i][0] == '-' || argv[i][0] == '+') && argv[i][1]; i++) {
        const char *o = argv[i] + 1;
        int on = argv[i][0] == '-';
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (; *o; o++) {
            switch (*o) {
            case 'c': command = ""; break;
            case 's': from_stdin = 1; break;
            case 'i': force_i = 1; break;
            case 'l': login = 1; break;
            case 'e': sh.errexit = on; break;
            case 'u': sh.nounset = on; break;
            case 'x': sh.xtrace = on; break;
            case 'f': sh.noglob = on; break;
            default:
                sh_error("-%c: unknown option", *o);
                return 2;
            }
        }
    }
    if (command) {
        if (i >= argc) {
            sh_error("-c: command required");
            return 2;
        }
        command = argv[i++];
        if (i < argc)
            sh.arg0 = argv[i++];
    } else if (i < argc && !from_stdin) {
        script = argv[i++];
        sh.arg0 = (char *)script;
    }
    sh.args.v = argv + i;
    sh.args.n = argc > i ? argc - i : 0;
    sh.interactive = force_i || (!command && !script && isatty(0) && isatty(2));

    if (getcwd(cwd, sizeof cwd))
        var_set("PWD", cwd);
    if (!var_get("PATH")) {
        var_set("PATH", "/bin:/usr/bin");
        var_export("PATH");
    }
    var_set("IFS", " \t\n");
    {
        char num[32];
        sprintf(num, "%ld", (long)getppid());
        var_set("PPID", num);
    }
    signals_init();

    if (login)
        run_file("/etc/profile", 0);
    if (command) {
        run_string(command);
    } else if (script) {
        int fd = open(script, O_RDONLY);
        if (fd < 0) {
            sh_error("cannot open %s: %s", script, strerror(errno));
            return 127;
        }
        close(fd);
        run_file(script, 1);
    } else if (sh.interactive) {
        const char *home = var_get("HOME");
        if (!var_get("PS1"))
            var_set("PS1", "$PWD \\$ ");
        if (home) {
            char *p = path_join(home, ".sh_history");
            history_load(p);
            free(p);
        }
        interact();
    } else {
        run_stdin();
    }
    sh_exit(sh.status);
    return 0;
}
