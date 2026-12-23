#!/bin/sh
# Command line behaviour of the driver, with our own stages. Usage: check.sh <bindir>
set -e
bin=$(cd "$1" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
export NCC_TOOLCHAIN=n2d
echo 'int f(int x) { return x + 1; }' > good.c
echo 'int f(int x) { return y; }' > bad.c

"$bin/ncc" -fsyntax-only -nostdinc good.c
if "$bin/ncc" -fsyntax-only -nostdinc bad.c 2> /dev/null; then echo "FAIL -fsyntax-only"; exit 1; fi
[ "$(ls)" = "$(printf 'bad.c\ngood.c')" ]
echo "ok ncc -fsyntax-only"
