#!/bin/sh
# Every public header compiles on its own and twice over, with the strict flags
# and nothing but our include directories; a few facts about their contents.
# usage (from libc/): headers.sh CC CONTRACT_INCLUDE_DIR
set -eu
cc="$1 -std=c99 -pedantic -Wall -Wextra -Werror -ffreestanding -nostdinc -Iinclude -I$2 -fsyntax-only -x c -"
n=0
all=
for h in $(cd include && find . -name '*.h' | sed 's|^\./||' | sort); do
    printf '#include <%s>\n#include <%s>\ntypedef int dummy_;\n' "$h" "$h" | $cc
    all="$all#include <$h>\n"
    n=$((n + 1))
done
printf "$all"'
struct s_ { char c; int x; };
/* not an integer constant expression for GCC, but fine in initialisers */
static size_t off_ = offsetof(struct s_, x);
size_t o_(void);
size_t o_(void) { return off_; }
double d_(void);
double d_(void) { return HUGE_VAL + INFINITY + NAN; }
int u_(int c);
int u_(int c) { assert(c); errno = ENOENT; return INT32_MAX > c && SIZE_MAX > 0 && BUFSIZ; }
' | $cc
echo "headers  $n compile alone, twice and together"
