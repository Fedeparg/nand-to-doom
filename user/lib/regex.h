/* POSIX basic and extended regular expressions (leftmost-longest). Our own
 * design: the pattern compiles to a small program; the extent of a match is
 * found by simulating it as an automaton, subexpressions by a memoised
 * backtracker, and only back-references need unbounded backtracking. */
#ifndef U_REGEX_H
#define U_REGEX_H

#include <stddef.h>

#define RE_EXTENDED 1
#define RE_ICASE 2
#define RE_NSUB 10
#define RE_NONE ((size_t)-1)

struct re;

struct re *re_compile(const char *pattern, int flags, const char **err);
/* Looks for the leftmost-longest match starting at or after `from` in s[0..len).
 * m, if not NULL, receives 2*RE_NSUB offsets (RE_NONE when unset). `^` matches
 * only at offset 0, and not there if notbol. Returns 1 if found. */
int re_search(const struct re *re, const char *s, size_t len, size_t from, int notbol, size_t *m);
int re_groups(const struct re *re);
void re_free(struct re *re);

#endif
