#!/bin/sh
# The formatting, parsing, stream and allocator objects must not call any
# floating point or 64-bit division helper (and difftime.o shows the pattern
# would catch one).
# usage: no-helpers.sh NM OBJDIR
set -eu
nm=$1
dir=$2
pattern=' U __([a-z]+(sf|df)[a-z0-9]*|(u?div|u?mod|mul)di3)$'
objs=
for o in vformat sprintf vscan sscanf strtod strtol stdio stdio_read stdio_write \
         stdio_printf stdio_file malloc gmtime mktime strftime; do
    objs="$objs $dir/$o.o"
done
# shellcheck disable=SC2086
if $nm -A $objs | grep -E "$pattern"; then
    echo "no-helpers: unexpected runtime helper calls (above)" >&2
    exit 1
fi
$nm -A "$dir/difftime.o" | grep -Eq "$pattern" || { echo "no-helpers: pattern is broken" >&2; exit 1; }
echo "no-helpers: ok"
