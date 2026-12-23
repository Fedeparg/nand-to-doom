/* Small helpers shared by every userland program. */
#ifndef U_UTIL_H
#define U_UTIL_H

#include <stddef.h>
#include <stdio.h>

extern const char *progname;

void warn(const char *fmt, ...);               /* "prog: message" */
void warn_errno(const char *what);             /* "prog: what: reason" */
void die(int status, const char *fmt, ...);
void usage(const char *text);                  /* exit 2 */

void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);

/* Growable byte string, always NUL terminated once anything was added. */
struct buf {
    char *p;
    size_t n, cap;
};
void buf_addc(struct buf *b, int c);
void buf_add(struct buf *b, const void *s, size_t n);
void buf_puts(struct buf *b, const char *s);
char *buf_str(struct buf *b);                  /* never NULL */
void buf_free(struct buf *b);

/* Growable NULL-terminated vector of strings. */
struct vec {
    char **v;
    int n, cap;
};
void vec_add(struct vec *v, char *s);
void vec_free(struct vec *v);                  /* frees the strings too */
void vec_sort(struct vec *v);

/* One line without its newline; 0 at end of input. *nl says whether there was one. */
int read_line(FILE *f, struct buf *b, int *nl);
/* Everything from a descriptor; -1 on read error. */
int read_all(int fd, struct buf *b);
int write_all(int fd, const void *p, size_t n);

char *path_join(const char *dir, const char *name);
const char *path_base(const char *path);
/* The last component without the slashes after it, as a new string ("/" for the root). */
char *path_last(const char *path);
/* "-" means standard input; NULL (after a warning) if it cannot be opened. */
FILE *open_input(const char *path);
void close_input(FILE *f);
/* Flush stdout and report write errors; returns the exit status to use. */
int finish_output(int status);
int parse_count(const char *s, long *out);     /* whole string is a decimal number */

#endif
