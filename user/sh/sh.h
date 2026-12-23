/* The shell: shared declarations. parse.c and expand.c only use the C library;
 * exec.c, builtins.c, edit.c and main.c use the POSIX layer. */
#ifndef SH_H
#define SH_H

#include <signal.h>
#include <sys/types.h>

#include "util.h"

/* ---- syntax tree ---- */

enum { R_IN, R_OUT, R_APPEND, R_CLOBBER, R_DUPIN, R_DUPOUT, R_RDWR, R_HERE };

struct redir {
    int type, fd;
    char *word;             /* target as written, or the here-document body */
    int quoted;             /* here-document with a quoted delimiter */
    struct redir *next;
};

enum { N_CMD, N_PIPE, N_AND, N_OR, N_NOT, N_SEQ, N_BG, N_SUBSHELL, N_GROUP,
       N_IF, N_WHILE, N_UNTIL, N_FOR, N_CASE, N_FUNC };

struct node;

struct caseitem {
    struct vec pats;
    struct node *body;
    struct caseitem *next;
};

struct node {
    int type;
    struct node *a, *b, *c;         /* children: operands / cond, body, else */
    struct vec words, assigns;      /* as written, quotes included */
    struct redir *redirs;
    struct caseitem *items;
    char *name;                     /* for variable, function name, case word */
    int for_in;                     /* `for x in ...` rather than `for x` */
};

void node_free(struct node *n);
struct node *node_copy(const struct node *n);

/* ---- parser ---- */

enum { PARSE_OK, PARSE_EOF, PARSE_MORE, PARSE_ERROR };

struct source;
struct source *source_new(const char *text);
void source_free(struct source *s);
/* The next complete command (NULL for an empty line). */
int parse_command(struct source *s, struct node **out);
const char *parse_error(const struct source *s);
/* Skips a command substitution: p points after "$(". Returns the position after
 * the matching ")", or NULL if it is not there. */
const char *parse_skip_subst(const char *p);
/* NULL if the name is not an alias. */
extern const char *(*parse_alias_lookup)(const char *name);
int is_name(const char *s);
int is_assignment(const char *s);
int is_reserved(const char *s);

/* ---- variables ---- */

const char *var_get(const char *name);
void var_set(const char *name, const char *value);      /* value NULL: just declare */
void var_export(const char *name);
void var_unset(const char *name);
void var_import(char **envp);
char **var_environ(void);                              /* fresh vector for execve */
void var_print(int exported_only);

struct args {
    char **v;               /* $1 is v[0] */
    int n;
};

/* ---- shell state ---- */

struct shell {
    int status;                     /* $? */
    int subst_status;               /* of the last command substitution */
    pid_t pid, bg_pid;
    char *arg0;
    struct args args;
    int errexit, xtrace, nounset, noglob;
    int interactive;
    int expand_error;
};
extern struct shell sh;

/* ---- expansion ---- */

/* Arguments: tilde, parameters, substitutions, splitting and globbing. */
void expand_words(char *const *words, int n, struct vec *out);
char *expand_single(const char *word);          /* no splitting, no globbing */
char *expand_pattern(const char *word);         /* quoted characters escaped */
char *expand_heredoc(const char *body);
long long arith_eval(const char *expr, int *ok);
void sh_error(const char *fmt, ...);

/* provided by exec.c: run text and capture its output */
char *command_substitution(const char *text);

/* ---- execution ---- */

enum { FLOW_NONE, FLOW_BREAK, FLOW_CONTINUE, FLOW_RETURN, FLOW_INTR };
extern int flow, flow_count, loop_depth, func_depth;
extern volatile sig_atomic_t got_int;

#define RUN_EXEC 1          /* this process may be replaced by the command */

int run_node(struct node *n, int flags);
/* Parses and runs a whole text. */
int run_string(const char *text);
int run_file(const char *path, int missing_is_error);
void sh_exit(int status);
void run_pending_traps(void);
void set_trap(int sig, const char *cmd);
void print_traps(void);
void signals_init(void);
int wait_for(pid_t pid);
int wait_all(void);
int bg_status(pid_t pid);

struct func {
    char *name;
    struct node *body;
    int refs, dead;
    struct func *next;
};
extern struct func *functions;
struct func *func_find(const char *name);
void func_unset(const char *name);

/* A command found in PATH (malloc'd), or NULL. *noexec: found but not executable. */
char *path_search(const char *name, int *noexec);
void exec_program(char **argv, char **envp);    /* does not return */
int apply_redirs_permanently(struct redir *r);
int move_fd_high(int fd);

/* ---- builtins ---- */

typedef int (*builtin_fn)(int argc, char **argv);
builtin_fn builtin_find(const char *name);
const char *builtin_name(int i);        /* NULL past the end */
int builtin_is_special(const char *name);
const char *alias_get(const char *name);
const char *alias_name(int i);
void local_push_scope(void);
void local_pop_scope(void);

/* ---- line editor ---- */

/* NULL at end of input. *interrupted is set when the line was abandoned. */
char *edit_line(const char *prompt, int *interrupted);
void history_add(const char *line);
void history_load(const char *path);
void history_save(const char *path);
void history_print(void);

#endif
