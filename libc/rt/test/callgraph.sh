#!/bin/sh
# Fail if the target objects of the runtime can recurse or need an outside symbol.
# usage: callgraph.sh "<nm command>" "<objdump command>" obj...
set -eu
nm=$1
objdump=$2
shift 2
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

$nm -g "$@" > "$tmp/nm"
awk 'NF == 3 && $2 != "U" { print $3 }' "$tmp/nm" | sort -u > "$tmp/def"
awk 'NF == 2 && $1 == "U" { print $2 }' "$tmp/nm" | sort -u > "$tmp/undef"
missing=$(comm -13 "$tmp/def" "$tmp/undef")
if [ -n "$missing" ]; then
    echo "callgraph: symbols needed from outside librt: $missing" >&2
    exit 1
fi

# edges "caller callee" from the call relocations
$objdump -dr "$@" > "$tmp/dis"
awk '/^[0-9a-f]+ <.*>:$/ { f = $2; sub(/^</, "", f); sub(/>:$/, "", f); next }
     /R_RISCV_(CALL|CALL_PLT|JAL)[ \t]/ { g = $NF; sub(/[+-]0x.*/, "", g); print f, g }' \
    "$tmp/dis" | sort -u > "$tmp/edges"
self=$(awk '$1 == $2' "$tmp/edges")
if [ -n "$self" ]; then
    echo "callgraph: self recursion: $self" >&2
    exit 1
fi
if ! tsort "$tmp/edges" > /dev/null; then
    echo "callgraph: mutual recursion" >&2
    exit 1
fi
# every public function of rt_api.h must be there
dir=$(dirname "$0")/..
for s in $(sed -n 's/.*RT(\(__[a-z0-9_]*\)).*/\1/p' "$dir/rt_api.h"); do
    grep -qx "$s" "$tmp/def" || { echo "callgraph: $s is missing" >&2; exit 1; }
done
echo "callgraph: $(wc -l < "$tmp/edges") call edges, acyclic, self-contained"
