/* A tiny shell: words, quotes, ";", "&", "|", "<", ">", ">>", builtins cd and
 * exit (and poweroff). Reads the console, a script, or -c TEXT. */
#include "mini.h"

#define MAXW 64

static char **environ_;
static int last_status;

struct cmd {
    char *argv[MAXW];
    int argc;
    char *in, *out;
    int append;
};

static char *pos;               /* parse position in the current line */
static char words[2048];        /* storage for the words of the current line */
static u32 words_len;

/* Next token: an operator character, 'w' for a word (in *w), or 0 at the end. */
static int token(char **w)
{
    char q = 0;
    while (*pos == ' ' || *pos == '\t') pos++;
    if (!*pos || *pos == '#') return 0;
    if (*pos == '|' || *pos == ';' || *pos == '&' || *pos == '<') return *pos++;
    if (*pos == '>') {
        pos++;
        if (*pos != '>') return '>';
        pos++;
        return 'a';
    }
    *w = words + words_len;
    for (; *pos; pos++) {
        if (q) {
            if (*pos == q) {
                q = 0;
                continue;
            }
        } else if (*pos == '\'' || *pos == '"') {
            q = *pos;
            continue;
        } else if (*pos == ' ' || *pos == '\t' || *pos == '|' || *pos == ';' || *pos == '&' ||
                   *pos == '<' || *pos == '>') {
            break;
        }
        if (words_len < sizeof words - 2) words[words_len++] = *pos;
    }
    words[words_len++] = 0;
    return 'w';
}

static void redirect(const char *name, u32 flags, int to)
{
    int fd = sys_open(name, flags);
    if (fd < 0) {
        dprint(2, "sh: %s: error %d\n", name, -fd);
        sys_exit(1);
    }
    if (fd != to) {
        sys_dup3(fd, to, 0);
        sys_close(fd);
    }
}

static void run_child(struct cmd *c)
{
    char path[256];
    int r;

    on_signal(N2D_SIGINT, (void (*)(int))N2D_SIG_DFL, 0);
    if (c->in) redirect(c->in, N2D_O_RDONLY, 0);
    if (c->out)
        redirect(c->out, N2D_O_WRONLY | N2D_O_CREAT | (c->append ? N2D_O_APPEND : N2D_O_TRUNC), 1);
    if (c->argc == 0) sys_exit(0);
    for (r = 0; c->argv[0][r] && c->argv[0][r] != '/'; r++) {}
    if (c->argv[0][r]) snprint(path, sizeof path, "%s", c->argv[0]);
    else snprint(path, sizeof path, "/bin/%s", c->argv[0]);
    r = sys_execve(path, c->argv, environ_);
    if (r == -N2D_ENOENT) dprint(2, "sh: %s: not found\n", c->argv[0]);
    else dprint(2, "sh: %s: error %d\n", c->argv[0], -r);
    sys_exit(127);
}

static int builtin(struct cmd *c)
{
    if (c->argc == 0) return 0;
    if (str_eq(c->argv[0], "exit")) {
        int v = 0;
        const char *p = c->argc > 1 ? c->argv[1] : "";
        while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
        sys_exit(c->argc > 1 ? v : last_status);
    }
    if (str_eq(c->argv[0], "poweroff")) SC1(SYS_reboot, 0);
    if (str_eq(c->argv[0], "cd")) {
        const char *d = c->argc > 1 ? c->argv[1] : "/";
        int r = sys_chdir(d);
        if (r < 0) dprint(2, "cd: %s: error %d\n", d, -r);
        last_status = r < 0;
        return 1;
    }
    return 0;
}

/* Parse and run one line. */
static void run_line(char *l)
{
    static struct cmd cmds[8];

    pos = l;
    words_len = 0;
    for (;;) {
        int n = 0, t, i, in = -1, pids[8], bg = 0;
        char *w = NULL;

        memset(cmds, 0, sizeof cmds);
        for (;;) {
            struct cmd *c = &cmds[n];
            t = token(&w);
            if (t == 'w') {
                if (c->argc < MAXW - 1) c->argv[c->argc++] = w;
            } else if (t == '<' || t == '>' || t == 'a') {
                char *f = NULL;
                if (token(&f) != 'w') {
                    dprint(2, "sh: file name expected\n");
                    last_status = 2;
                    return;
                }
                if (t == '<') c->in = f;
                else c->out = f;
                if (t == 'a') c->append = 1;
            } else if (t == '|') {
                if (c->argc == 0 || n == 7) {
                    dprint(2, "sh: bad pipeline\n");
                    last_status = 2;
                    return;
                }
                n++;
            } else {
                bg = t == '&';
                break;
            }
        }
        if (n > 0 || cmds[0].argc || cmds[0].out || cmds[0].in) {
            if (n > 0 || !builtin(&cmds[0])) {
                for (i = 0; i <= n; i++) {
                    int p[2];
                    if (i < n && sys_pipe2(p, 0) < 0) {
                        dprint(2, "sh: no pipe\n");
                        return;
                    }
                    pids[i] = sys_fork();
                    if (pids[i] == 0) {
                        if (in >= 0) {
                            sys_dup3(in, 0, 0);
                            sys_close(in);
                        }
                        if (i < n) {
                            sys_close(p[0]);
                            sys_dup3(p[1], 1, 0);
                            sys_close(p[1]);
                        }
                        if (bg) on_signal(N2D_SIGINT, (void (*)(int))N2D_SIG_IGN, 0);
                        run_child(&cmds[i]);
                    }
                    if (pids[i] < 0) dprint(2, "sh: cannot fork: error %d\n", -pids[i]);
                    if (in >= 0) sys_close(in);
                    if (i < n) {
                        sys_close(p[1]);
                        in = p[0];
                    }
                }
                for (i = 0; !bg && i <= n; i++) {
                    int st = 0, r;
                    if (pids[i] < 0) continue;
                    while ((r = sys_wait4(pids[i], &st, 0)) == -N2D_EINTR) {}
                    if (i == n) last_status = WSIG(st) ? 128 + WSIG(st) : WCODE(st);
                }
            }
        }
        if (t == 0) return;
    }
}

static void on_int(int sig) { (void)sig; }

/* Read a line of any source byte by byte; -1 at the end. */
static int read_line(int fd, char *b, int size)
{
    int n = 0, r;
    char c;
    for (;;) {
        r = sys_read(fd, &c, 1);
        if (r == -N2D_EINTR) return -2;
        if (r <= 0) {
            if (n == 0) return -1;
            break;
        }
        if (c == '\n') break;
        if (n < size - 1) b[n++] = c;
    }
    b[n] = 0;
    return n;
}

int main(int argc, char **argv, char **envp);
int main(int argc, char **argv, char **envp)
{
    static char line[1024];
    int fd = 0, prompt = argc < 2, r;

    environ_ = envp;
    if (argc > 2 && str_eq(argv[1], "-c")) {
        run_line(argv[2]);
        return last_status;
    }
    if (argc > 1) {
        fd = sys_open(argv[1], N2D_O_RDONLY | N2D_O_CLOEXEC);
        if (fd < 0) {
            dprint(2, "sh: %s: error %d\n", argv[1], -fd);
            return 127;
        }
    }
    on_signal(N2D_SIGINT, on_int, 0);
    for (;;) {
        if (prompt) dprint(1, "$ ");
        r = read_line(fd, line, sizeof line);
        if (r == -1) break;
        if (r >= 0) run_line(line);
        while (sys_wait4(-1, NULL, N2D_WNOHANG) > 0) {}     /* background children */
    }
    return last_status;
}
