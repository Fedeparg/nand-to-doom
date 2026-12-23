#!/bin/sh
# Host-only tests of nar. Usage: check.sh <bindir>
set -e
bin=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
printf '.text\n.globl one\none: ret\n' > short.s
printf '.text\n.globl two\ntwo: ret\n.weak three\nthree: ret\n' > a_rather_long_member_name.s
"$bin/nas" short.s -o short.o
"$bin/nas" a_rather_long_member_name.s -o a_rather_long_member_name.o
printf 'odd' > text.txt
"$bin/nar" rcs lib.a short.o a_rather_long_member_name.o text.txt
printf 'short.o\na_rather_long_member_name.o\ntext.txt\n' > want
"$bin/nar" t lib.a | diff want -
mkdir out
(cd out && "$bin/nar" x ../lib.a)
for f in short.o a_rather_long_member_name.o text.txt; do cmp $f out/$f; done
cp lib.a first.a
"$bin/nar" rcs lib.a short.o
cmp first.a lib.a
rm lib.a
"$bin/nar" rcs lib.a short.o a_rather_long_member_name.o text.txt
cmp first.a lib.a
echo "ok nar rcs, t, x, replace, deterministic"
"$bin/nar" rcs empty.a
"$bin/nar" t empty.a
status=0
"$bin/nar" t missing.a 2>/dev/null || status=$?
[ $status = 1 ]
printf 'junk' > bad.a
status=0
"$bin/nar" t bad.a 2>/dev/null || status=$?
[ $status = 1 ]
echo "ok nar must-fail cases"
