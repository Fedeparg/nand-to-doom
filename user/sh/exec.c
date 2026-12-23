/* Running the syntax tree: processes, pipes, redirections, traps. */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "glob.h"
#include "sh.h"

struct shell sh;
int flow, flow_count, loop_depth, func_depth;
volatile sig_atomic_t got_int;
struct func *functions;

static volatile sig_atomic_t trap_pending[32], any_trap;
static char *traps[32];             /* 0 is EXIT */
static int noerr;                   /* inside a condition: errexit is off */

/* ---- signals ---- */

static void on_int(int sig)
{
    (void)sig;
    got_int = 1;
    if (traps[SIGINT]) {
        trap_pending[SIGINT] = 1;
        any_trap = 1;
    }
}

static void on_trap(int sig)
{
    signal(sig, on_trap);
    trap_pending[sig] = 1;
    any_trap = 1;
}

/* Handlers without SA_RESTART, so that blocking calls come back. */
static void set_handler(int sig, void (*fn)(int))
{
    struct sigaction act;
    memset(&act, 0, sizeof act);
    act.sa_handler = fn;
    sigemptyset(&act.sa_mask);
    sigaction(sig, &act, NULL);
}

void signals_init(void)
{
    if (sh.interactive) {
        set_handler(SIGINT, on_int);
        set_handler(SIGQUIT, SIG_IGN);
        set_handler(SIGTERM, SIG_IGN);
    }
}

/* In a forked child that goes on running shell code or another program. */
static void child_signals(int background)
{
    int i;

    for (i = 1; i < 32; i++)
        if (traps[i] && *traps[i]) {
            set_handler(i, SIG_DFL);
            free(traps[i]);
            traps[i] = NULL;
        }
    free(traps[0]);
    traps[0] = NULL;
    if (sh.interactive) {
        set_handler(SIGINT, SIG_DFL);
        set_handler(SIGQUIT, SIG_DFL);
        set_handler(SIGTERM, SIG_DFL);
    }
    if (background) {
        set_handler(SIGINT, SIG_IGN);
        set_handler(SIGQUIT, SIG_IGN);
    }
    sh.interactive = 0;
    got_int = 0;
    any_trap = 0;
}

void set_trap(int sig, const char *cmd)
{
    free(traps[sig]);
    traps[sig] = cmd ? xstrdup(cmd) : NULL;
    if (!sig)
        return;
    if (cmd)
        set_handler(sig, !*cmd ? SIG_IGN : sig == SIGINT && sh.interactive ? on_int : on_trap);
    else if (sh.interactive && sig == SIGINT)
        set_handler(sig, on_int);
    else if (sh.interactive && (sig == SIGQUIT || sig == SIGTERM))
        set_handler(sig, SIG_IGN);
    else
        set_handler(sig, SIG_DFL);
}

void print_traps(void)
{
    int i;
    for (i = 0; i < 32; i++)
        if (traps[i])
            printf("trap -- '%s' %d\n", traps[i], i);
}

void run_pending_traps(void)
{
    int i, status = sh.status;

    if (!any_trap)
        return;
    any_trap = 0;
    for (i = 1; i < 32; i++)
        if (trap_pending[i]) {
            trap_pending[i] = 0;
            if (traps[i] && *traps[i]) {
                run_string(traps[i]);
                sh.status = status;
            }
        }
}

void sh_exit(int status)
{
    if (traps[0]) {
        char *t = traps[0];
        traps[0] = NULL;
        sh.status = status;
        flow = FLOW_NONE;
        run_string(t);
        free(t);
    }
    if (sh.interactive) {
        const char *home = var_get("HOME");
        if (home) {
            char *p = path_join(home, ".sh_history");
            history_save(p);
            free(p);
        }
    }
    fflush(stdout);
    _exit(status & 255);
}

/* ---- jobs ---- */

#define MAXBG 64

static struct {
    pid_t pid;
    int done, status;
} bg[MAXBG];
static int nbg;

static int exit_code(int status)
{
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
}

static void note_reaped(pid_t pid, int status)
{
    int i;
    for (i = 0; i < nbg; i++)
        if (bg[i].pid == pid && !bg[i].done) {
            bg[i].done = 1;
            bg[i].status = exit_code(status);
        }
}

static void add_bg(pid_t pid)
{
    int i, j;

    if (nbg == MAXBG) {
        /* drop the oldest finished entry, or the oldest one */
        for (i = 0; i < nbg - 1 && !bg[i].done; i++)
            ;
        for (j = i; j < nbg - 1; j++)
            bg[j] = bg[j + 1];
        nbg--;
    }
    bg[nbg].pid = pid;
    bg[nbg].done = 0;
    bg[nbg].status = 0;
    nbg++;
    sh.bg_pid = pid;
}

static void forget_bg(int i)
{
    for (; i < nbg - 1; i++)
        bg[i] = bg[i + 1];
    nbg--;
}

/* The exit status of a foreground child, with what its end means for the shell. */
static int ended(int status)
{
    if (WIFSIGNALED(status)) {
        int sig = WTERMSIG(status);
        if (sig == SIGINT) {
            if (sh.interactive) {
                flow = FLOW_INTR;
                write_all(2, "\n", 1);
            } else if (got_int) {
                flow = FLOW_INTR;
            }
        } else if (sh.interactive && sig != SIGPIPE) {
            sh_error("%s", strsignal(sig));
        }
    } else if (got_int && sh.interactive) {
        got_int = 0;            /* the program handled ^C itself */
    }
    return exit_code(status);
}

/* Waits for foreground children, which may end in any order, and returns the
 * exit status of the last one. The pids are cleared as they are reaped. */
static int wait_for_each(pid_t *pids, int n)
{
    int left = n, i, status, last = 127 << 8;

    while (left) {
        pid_t r = waitpid(-1, &status, 0);
        if (r < 0) {
            if (errno != EINTR)
                return 127;
            continue;
        }
        for (i = 0; i < n && pids[i] != r; i++)
            ;
        if (i == n) {
            note_reaped(r, status);
            continue;
        }
        pids[i] = 0;
        left--;
        if (i == n - 1)
            last = status;
        else
            ended(status);
    }
    return ended(last);
}

int wait_for(pid_t pid)
{
    return wait_for_each(&pid, 1);
}

int bg_status(pid_t pid)
{
    int i, status;

    for (i = 0; i < nbg; i++)
        if (bg[i].pid == pid)
            break;
    if (i == nbg)
        return 127;
    while (!bg[i].done) {
        pid_t r = waitpid(-1, &status, 0);
        if (r > 0)
            note_reaped(r, status);
        else if (errno != EINTR || got_int)
            return 128 + SIGINT;
    }
    status = bg[i].status;
    forget_bg(i);
    return status;
}

int wait_all(void)
{
    while (nbg) {
        int r = bg_status(bg[0].pid);
        if (got_int)
            return r;
    }
    return 0;
}

static void reap_background(void)
{
    int status;
    pid_t r;
    while ((r = waitpid(-1, &status, WNOHANG)) > 0)
        note_reaped(r, status);
}

static pid_t do_fork(void)
{
    pid_t pid;
    fflush(stdout);
    fflush(stderr);
    pid = fork();
    if (pid < 0)
        sh_error("cannot fork: %s", strerror(errno));
    return pid;
}

/* ---- redirections ---- */

struct saved {
    int fd, copy;           /* copy < 0: fd was closed */
};

struct savelist {
    struct saved v[16];
    int n;
};

int move_fd_high(int fd)
{
    int high = fcntl(fd, F_DUPFD, 20);
    if (high < 0)
        return fd;
    fcntl(high, F_SETFD, FD_CLOEXEC);
    close(fd);
    return high;
}

static void save_fd(struct savelist *s, int fd)
{
    if (!s || s->n == 16)
        return;
    s->v[s->n].fd = fd;
    s->v[s->n].copy = fcntl(fd, F_DUPFD, 20);
    if (s->v[s->n].copy >= 0)
        fcntl(s->v[s->n].copy, F_SETFD, FD_CLOEXEC);
    s->n++;
}

static void restore(struct savelist *s)
{
    fflush(stdout);
    fflush(stderr);
    while (s->n) {
        struct saved *v = &s->v[--s->n];
        if (v->copy < 0) {
            close(v->fd);
        } else {
            dup2(v->copy, v->fd);
            close(v->copy);
        }
    }
}

static int heredoc_fd(const char *body)
{
    static int count;
    char path[64];
    int fd;

    sprintf(path, "/tmp/.sh-%ld-%d", (long)getpid(), count++);
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
        return -1;
    if (write_all(fd, body, strlen(body))) {
        int e = errno;
        close(fd);
        unlink(path);
        errno = e;
        return -1;
    }
    close(fd);
    fd = open(path, O_RDONLY);
    unlink(path);
    return fd;
}

static int redirect(struct redir *r, struct savelist *saved)
{
    fflush(stdout);
    fflush(stderr);
    for (; r; r = r->next) {
        int fd = -1;
        char *target;

        if (r->type == R_HERE) {
            char *body = r->quoted ? xstrdup(r->word) : expand_heredoc(r->word);
            fd = heredoc_fd(body);
            free(body);
            if (fd < 0) {
                sh_error("cannot create here-document: %s", strerror(errno));
                return -1;
            }
        } else {
            target = expand_single(r->word);
            if (sh.expand_error) {
                free(target);
                return -1;
            }
            if (r->type == R_DUPIN || r->type == R_DUPOUT) {
                long from;
                if (!strcmp(target, "-")) {
                    save_fd(saved, r->fd);
                    close(r->fd);
                    free(target);
                    continue;
                }
                if (!parse_count(target, &from) || fcntl((int)from, F_GETFD) < 0) {
                    sh_error("%s: bad file descriptor", target);
                    free(target);
                    return -1;
                }
                save_fd(saved, r->fd);
                dup2((int)from, r->fd);
                free(target);
                continue;
            }
            switch (r->type) {
            case R_IN: fd = open(target, O_RDONLY); break;
            case R_APPEND: fd = open(target, O_WRONLY | O_CREAT | O_APPEND, 0666); break;
            case R_RDWR: fd = open(target, O_RDWR | O_CREAT, 0666); break;
            default: fd = open(target, O_WRONLY | O_CREAT | O_TRUNC, 0666); break;
            }
            if (fd < 0) {
                sh_error("%s: %s", target, strerror(errno));
                free(target);
                return -1;
            }
            free(target);
        }
        if (fd == r->fd) {          /* the descriptor was closed */
            if (saved && saved->n < 16) {
                saved->v[saved->n].fd = fd;
                saved->v[saved->n].copy = -1;
                saved->n++;
            }
        } else {
            save_fd(saved, r->fd);
            dup2(fd, r->fd);
            close(fd);
        }
    }
    return 0;
}

int apply_redirs_permanently(struct redir *r) { return redirect(r, NULL); }

/* ---- commands ---- */

char *path_search(const char *name, int *noexec)
{
    const char *path = var_get("PATH"), *end;
    struct stat st;

    if (noexec)
        *noexec = 0;
    if (strchr(name, '/')) {
        if (stat(name, &st))
            return NULL;
        if (S_ISREG(st.st_mode) && (st.st_mode & 0111))
            return xstrdup(name);
        if (noexec)
            *noexec = 1;
        return NULL;
    }
    if (!path)
        path = "/bin";
    for (; *name; path = end + 1) {
        char *dir, *full;
        end = strchr(path, ':');
        dir = xstrndup(path, end ? (size_t)(end - path) : strlen(path));
        full = path_join(*dir ? dir : ".", name);
        free(dir);
        if (!stat(full, &st) && S_ISREG(st.st_mode)) {
            if (st.st_mode & 0111)
                return full;
            if (noexec)
                *noexec = 1;
        }
        free(full);
        if (!end)
            break;
    }
    return NULL;
}

/* Replaces the process with the program; argv[0] is looked up in PATH. */
void exec_program(char **argv, char **envp)
{
    int noexec, e;
    char *path = path_search(argv[0], &noexec);

    if (!path) {
        sh_error("%s: %s", argv[0], noexec ? "permission denied"
                 : strchr(argv[0], '/') ? "no such file or directory" : "not found");
        _exit(noexec ? 126 : 127);
    }
    execve(path, argv, envp);
    e = errno;
    if (e == ENOEXEC) {             /* a script without #! */
        struct args a;
        int i = 0;
        while (argv[i + 1])
            i++;
        a.v = argv + 1;
        a.n = i;
        sh.args = a;
        sh.arg0 = path;
        run_file(path, 1);
        sh_exit(sh.status);
    }
    sh_error("%s: %s", argv[0], strerror(e));
    _exit(126);
}

static void trace(const struct vec *assigns, const struct vec *args)
{
    const char *ps4 = var_get("PS4");
    int i, first = 1;

    fflush(stdout);
    fputs(ps4 ? ps4 : "+ ", stderr);
    for (i = 0; i < assigns->n + args->n; i++) {
        fprintf(stderr, "%s%s", first ? "" : " ",
                i < assigns->n ? assigns->v[i] : args->v[i - assigns->n]);
        first = 0;
    }
    fputc('\n', stderr);
}

struct func *func_find(const char *name)
{
    struct func *f;
    for (f = functions; f; f = f->next)
        if (!strcmp(f->name, name))
            return f;
    return NULL;
}

static void func_release(struct func *f)
{
    if (--f->refs == 0) {
        node_free(f->body);
        free(f->name);
        free(f);
    }
}

void func_unset(const char *name)
{
    struct func **p;
    for (p = &functions; *p; p = &(*p)->next)
        if (!strcmp((*p)->name, name)) {
            struct func *f = *p;
            *p = f->next;
            func_release(f);
            return;
        }
}

static void func_define(const char *name, const struct node *body)
{
    struct func *f = xmalloc(sizeof *f);

    func_unset(name);
    f->name = xstrdup(name);
    f->body = node_copy(body);
    f->refs = 1;
    f->next = functions;
    functions = f;
}

static int call_function(struct func *f, struct vec *args, int flags)
{
    struct args saved = sh.args;
    int saved_loop = loop_depth, status;

    if (func_depth > 200) {
        sh_error("%s: recursion too deep", f->name);
        return 2;
    }
    f->refs++;
    sh.args.v = args->v + 1;
    sh.args.n = args->n - 1;
    loop_depth = 0;
    func_depth++;
    local_push_scope();
    status = run_node(f->body, flags & ~RUN_EXEC);
    local_pop_scope();
    func_depth--;
    loop_depth = saved_loop;
    sh.args = saved;
    if (flow == FLOW_RETURN) {
        flow = FLOW_NONE;
        status = sh.status;
    }
    func_release(f);
    return status;
}

/* NAME=value words; returns the previous values when they are temporary. */
struct oldvar {
    char *name, *value;
    int existed;
};

static int apply_assignments(struct vec *as, struct oldvar *old, int export_them)
{
    int i;

    for (i = 0; i < as->n; i++) {
        char *name = xstrndup(as->v[i], (size_t)(strchr(as->v[i], '=') - as->v[i]));
        char *value = strchr(as->v[i], '=') + 1;
        if (old) {
            const char *v = var_get(name);
            old[i].name = xstrdup(name);
            old[i].value = v ? xstrdup(v) : NULL;
            old[i].existed = v != NULL;
        }
        var_set(name, value);
        if (export_them)
            var_export(name);
        free(name);
    }
    return 0;
}

static void restore_assignments(struct oldvar *old, int n)
{
    while (n-- > 0) {
        if (old[n].existed)
            var_set(old[n].name, old[n].value);
        else
            var_unset(old[n].name);
        free(old[n].name);
        free(old[n].value);
    }
}

static void assign_word(const char *word)
{
    const char *eq = strchr(word, '=');
    char *name = xstrndup(word, (size_t)(eq - word));
    var_set(name, eq + 1);
    free(name);
}

static int run_simple(struct node *n, int flags)
{
    struct vec args = { NULL, 0, 0 }, assigns = { NULL, 0, 0 };
    struct savelist saved;
    struct func *f = NULL;
    builtin_fn b = NULL;
    int i, status = 0;

    saved.n = 0;
    sh.expand_error = 0;
    sh.subst_status = 0;
    expand_words(n->words.v, n->words.n, &args);
    for (i = 0; i < n->assigns.n && !sh.expand_error; i++) {
        /* name=value: the value is not split; without a command, the next one sees it */
        vec_add(&assigns, expand_single(n->assigns.v[i]));
        if (!args.n && !sh.expand_error)
            assign_word(assigns.v[i]);
    }
    if (sh.expand_error)
        goto fail;
    if (sh.xtrace && (args.n || assigns.n))
        trace(&assigns, &args);

    if (!args.n) {
        if (redirect(n->redirs, &saved))
            status = 1;
        else
            status = sh.subst_status;
        restore(&saved);
        goto done;
    }

    if (!builtin_is_special(args.v[0]))
        f = func_find(args.v[0]);
    if (!f)
        b = builtin_find(args.v[0]);

    if (f || b) {
        struct oldvar *old = NULL;
        int special = b && builtin_is_special(args.v[0]);

        if (!strcmp(args.v[0], "exec")) {
            if (redirect(n->redirs, NULL)) {
                status = 2;
                if (!sh.interactive)
                    sh_exit(2);
                goto done;
            }
        } else if (redirect(n->redirs, &saved)) {
            restore(&saved);
            status = 2;
            goto done;
        }
        if (!special && assigns.n)
            old = xmalloc((size_t)assigns.n * sizeof *old);
        apply_assignments(&assigns, old, old != NULL);
        if (f) {
            status = call_function(f, &args, flags);
        } else {
            status = b(args.n, args.v);
            if (fflush(stdout) || ferror(stdout)) {
                clearerr(stdout);
                if (!status) {
                    sh_error("%s: write error", args.v[0]);
                    status = 1;
                }
            }
        }
        if (old) {
            restore_assignments(old, assigns.n);
            free(old);
        }
        restore(&saved);
    } else {
        int here = (flags & RUN_EXEC) && !traps[0];      /* an EXIT trap still has to run */
        pid_t pid = here ? 0 : do_fork();
        if (pid == 0) {
            if (!here)
                child_signals(0);
            if (redirect(n->redirs, NULL))
                _exit(2);
            apply_assignments(&assigns, NULL, 1);
            exec_program(args.v, var_environ());
        }
        status = pid < 0 ? 2 : wait_for(pid);
    }
done:
    vec_free(&args);
    vec_free(&assigns);
    return status;
fail:
    vec_free(&args);
    vec_free(&assigns);
    if (!sh.interactive)
        sh_exit(2);
    return 2;
}

static int run_pipe(struct node *n)
{
    struct node **stages = NULL;
    pid_t *pids;
    struct node *p;
    int count = 1, i, in = -1, status = 0, started = 0;

    for (p = n; p->type == N_PIPE; p = p->a)
        count++;
    stages = xmalloc((size_t)count * sizeof *stages);
    pids = xmalloc((size_t)count * sizeof *pids);
    for (p = n, i = count - 1; i > 0; p = p->a, i--)
        stages[i] = p->b;
    stages[0] = p;
    for (i = 0; i < count; i++) {
        int fds[2] = { -1, -1 };
        if (i < count - 1 && pipe(fds)) {
            sh_error("cannot make a pipe: %s", strerror(errno));
            status = 2;
            break;
        }
        pids[i] = do_fork();
        if (pids[i] == 0) {
            child_signals(0);
            if (in >= 0 && in != 0) {
                dup2(in, 0);
                close(in);
            }
            if (fds[1] >= 0) {
                close(fds[0]);
                if (fds[1] != 1) {
                    dup2(fds[1], 1);
                    close(fds[1]);
                }
            }
            sh_exit(run_node(stages[i], RUN_EXEC));
        }
        if (in >= 0)
            close(in);
        if (fds[1] >= 0)
            close(fds[1]);
        in = fds[0];
        if (pids[i] < 0) {
            status = 2;
            break;
        }
        started++;
    }
    if (in >= 0)
        close(in);
    if (started == count)
        status = wait_for_each(pids, count);
    else if (started)
        wait_for_each(pids, started);        /* the status of the failure stays */
    free(stages);
    free(pids);
    return status;
}

static int interrupted(void)
{
    if (got_int && sh.interactive && !any_trap) {
        flow = FLOW_INTR;
        return 1;
    }
    return flow != FLOW_NONE;
}

/* Handles break and continue at the bottom of a loop body; 1 to leave. */
static int loop_flow(void)
{
    if (flow == FLOW_BREAK || flow == FLOW_CONTINUE) {
        if (--flow_count > 0)
            return 1;
        if (flow == FLOW_BREAK) {
            flow = FLOW_NONE;
            return 1;
        }
        flow = FLOW_NONE;
        return 0;
    }
    return interrupted();
}

static int run_compound(struct node *n, int flags)
{
    int status = 0, i;

    switch (n->type) {
    case N_GROUP:
        return run_node(n->a, flags);
    case N_IF:
        noerr++;
        status = run_node(n->a, 0);
        noerr--;
        if (flow)
            return status;
        if (!status)
            return run_node(n->b, flags);
        return n->c ? run_node(n->c, flags) : 0;
    case N_WHILE:
    case N_UNTIL:
        loop_depth++;
        for (;;) {
            int c;
            noerr++;
            c = run_node(n->a, 0);
            noerr--;
            if (flow) {
                if (loop_flow())
                    break;
                continue;
            }
            if ((c == 0) != (n->type == N_WHILE))
                break;
            status = run_node(n->b, 0);
            if (loop_flow())
                break;
        }
        loop_depth--;
        return status;
    case N_FOR: {
        struct vec list = { NULL, 0, 0 };
        sh.expand_error = 0;
        if (n->for_in)
            expand_words(n->words.v, n->words.n, &list);
        else
            for (i = 0; i < sh.args.n; i++)
                vec_add(&list, xstrdup(sh.args.v[i]));
        loop_depth++;
        for (i = 0; i < list.n; i++) {
            var_set(n->name, list.v[i]);
            status = run_node(n->b, 0);
            if (loop_flow())
                break;
        }
        loop_depth--;
        vec_free(&list);
        return status;
    }
    case N_CASE: {
        struct caseitem *c;
        char *subject = expand_single(n->name);
        for (c = n->items; c; c = c->next) {
            for (i = 0; i < c->pats.n; i++) {
                char *pat = expand_pattern(c->pats.v[i]);
                int hit = pat_match(pat, subject, 0);
                free(pat);
                if (hit)
                    break;
            }
            if (i < c->pats.n) {
                status = c->body ? run_node(c->body, flags) : 0;
                break;
            }
        }
        free(subject);
        return status;
    }
    default:
        return 0;
    }
}

int run_node(struct node *n, int flags)
{
    int status = 0, check = 0;
    pid_t pid;

    if (!n)
        return sh.status = 0;
    if (interrupted())
        return sh.status;
    run_pending_traps();
    switch (n->type) {
    case N_SEQ:
        run_node(n->a, 0);
        if (flow)
            return sh.status;
        return run_node(n->b, flags);
    case N_AND:
    case N_OR:
        noerr++;
        status = run_node(n->a, 0);
        noerr--;
        if (flow || (status == 0) != (n->type == N_AND))
            return status;
        return run_node(n->b, flags);
    case N_NOT:
        noerr++;
        status = !run_node(n->a, 0);
        noerr--;
        break;
    case N_BG:
        pid = do_fork();
        if (pid == 0) {
            child_signals(1);
            {
                int null = open("/dev/null", O_RDONLY);
                if (null > 0) {
                    dup2(null, 0);
                    close(null);
                }
            }
            sh_exit(run_node(n->a, RUN_EXEC));
        }
        if (pid > 0)
            add_bg(pid);
        break;
    case N_FUNC:
        func_define(n->name, n->a);
        break;
    case N_CMD:
        status = run_simple(n, flags);
        check = 1;
        break;
    case N_PIPE:
        status = run_pipe(n);
        check = 1;
        break;
    case N_SUBSHELL:
        if (traps[0])
            flags &= ~RUN_EXEC;
        pid = (flags & RUN_EXEC) ? 0 : do_fork();
        if (pid == 0) {
            if (!(flags & RUN_EXEC))
                child_signals(0);
            if (redirect(n->redirs, NULL))
                _exit(2);
            sh_exit(run_node(n->a, RUN_EXEC));
        }
        status = pid < 0 ? 2 : wait_for(pid);
        check = 1;
        break;
    default:
        if (n->redirs) {
            struct savelist saved;
            saved.n = 0;
            if (redirect(n->redirs, &saved))
                status = 2;
            else
                status = run_compound(n, flags & ~RUN_EXEC);
            restore(&saved);
        } else {
            status = run_compound(n, flags);
        }
        break;
    }
    if (flow != FLOW_RETURN)
        sh.status = status;
    if (check && status && sh.errexit && !noerr && !flow)
        sh_exit(status);
    run_pending_traps();
    return status;
}

/* ---- whole texts ---- */

static int run_source(struct source *src)
{
    int status = 0;

    for (;;) {
        struct node *n;
        int r = parse_command(src, &n);
        if (r == PARSE_EOF)
            break;
        if (r != PARSE_OK) {
            sh_error("%s", parse_error(src));
            status = sh.status = 2;
            if (!sh.interactive)
                sh_exit(2);
            break;
        }
        if (n) {
            status = run_node(n, 0);
            node_free(n);
        }
        if (flow)
            break;
    }
    return status;
}

int run_string(const char *text)
{
    struct source *src = source_new(text);
    int status = run_source(src);
    source_free(src);
    return status;
}

int run_file(const char *path, int missing_is_error)
{
    struct buf b = { NULL, 0, 0 };
    int fd = open(path, O_RDONLY), status;

    if (fd < 0) {
        if (missing_is_error) {
            sh_error("cannot open %s: %s", path, strerror(errno));
            return sh.status = 127;
        }
        return 0;
    }
    if (read_all(fd, &b)) {
        sh_error("%s: %s", path, strerror(errno));
        close(fd);
        buf_free(&b);
        return sh.status = 2;
    }
    close(fd);
    status = run_string(buf_str(&b));
    buf_free(&b);
    return status;
}

/* ---- command substitution ---- */

char *command_substitution(const char *text)
{
    struct buf out = { NULL, 0, 0 };
    int fds[2], status;
    pid_t pid;
    char *r;

    if (pipe(fds)) {
        sh_error("cannot make a pipe: %s", strerror(errno));
        sh.expand_error = 1;
        return xstrdup("");
    }
    pid = do_fork();
    if (pid == 0) {
        child_signals(0);
        close(fds[0]);
        if (fds[1] != 1) {
            dup2(fds[1], 1);
            close(fds[1]);
        }
        flow = FLOW_NONE;
        sh_exit(run_string(text));
    }
    close(fds[1]);
    read_all(fds[0], &out);
    close(fds[0]);
    status = pid < 0 ? 2 : wait_for(pid);
    reap_background();
    sh.subst_status = status;
    while (out.n && out.p[out.n - 1] == '\n')
        out.p[--out.n] = 0;
    r = xstrdup(buf_str(&out));
    buf_free(&out);
    return r;
}
