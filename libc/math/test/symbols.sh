#!/bin/sh
# libm.a must define every function of n2d_math.h and need nothing but itself,
# librt.a and the four mem* functions that a compiler may call implicitly
# (SOFTWARE.md s.2: libc.a provides them; GCC -Os does for struct copies).
# Everything <math.h> declares must be there too, but for the list below.
# usage: symbols.sh "<nm command>" libm.a librt.a n2d_math.h math.h
set -eu
nm=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

$nm -g "$2" > "$tmp/m"
$nm -g "$3" > "$tmp/rt"
awk 'NF == 3 && $2 != "U" { print $3 }' "$tmp/m" | sort -u > "$tmp/defm"
awk 'NF == 3 && $2 != "U" { print $3 }' "$tmp/m" "$tmp/rt" | sort -u > "$tmp/def"
awk 'NF == 2 && $1 == "U" { print $2 }' "$tmp/m" | sort -u > "$tmp/undef"
missing=$(comm -13 "$tmp/def" "$tmp/undef" |
    grep -vxE 'memcpy|memmove|memset|memcmp' || true)
if [ -n "$missing" ]; then
    echo "symbols: needed from outside libm and librt: $missing" >&2
    exit 1
fi
sed -n 's/.*N2D_M(\([a-z_0-9]*\))(.*/\1/p' "$4" | sort -u > "$tmp/api"
absent=$(comm -23 "$tmp/api" "$tmp/defm")
if [ -n "$absent" ]; then
    echo "symbols: declared but not defined: $absent" >&2
    exit 1
fi
# the functions of <math.h> that nobody has written yet
todo='(erf|erfc|lgamma|tgamma|fma)f?'
sed -n 's/^[a-z][a-z_ ]* \**\([a-z0-9_]*\)(.*);.*/\1/p' "$5" | grep -vxE "$todo" |
    sort -u > "$tmp/libc"
absent=$(comm -23 "$tmp/libc" "$tmp/defm")
if [ -n "$absent" ]; then
    echo "symbols: declared by math.h but not defined: $absent" >&2
    exit 1
fi
echo "symbols: $(wc -l < "$tmp/api") functions defined, nothing needed beyond libm, librt and mem*"
