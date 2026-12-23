/* Shell patterns (* ? [...] with backslash quoting) and pathname expansion. */
#ifndef U_GLOB_H
#define U_GLOB_H

#include "util.h"

#define PM_PERIOD 1     /* a leading '.' must be matched literally */
#define PM_PATHNAME 2   /* wildcards do not match '/' */

int pat_match(const char *pattern, const char *s, int flags);
int pat_has_magic(const char *pattern);
void pat_unescape(char *s);
/* Appends the sorted matches of the pattern to out; returns how many. */
int glob_expand(const char *pattern, struct vec *out);

#endif
