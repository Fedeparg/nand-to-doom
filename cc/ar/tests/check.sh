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

# nnm: names, kinds, members; -g, -u and -A.
printf '.text\n.globl f\nf: call g\nl: ret\n.data\n.globl d\nd: .word 1\n.bss\nb: .zero 4\n.section .rodata\nr: .word 2\n.weak w\n' > nm.s
"$bin/nas" nm.s -o nm.o
"$bin/nnm" nm.o > got
printf '00000000 b b\n00000000 D d\n00000000 T f\n         U g\n00000008 t l\n00000000 r r\n         w w\n' | diff - got
"$bin/nar" rcs nm.a nm.o a_rather_long_member_name.o
"$bin/nnm" -A -g nm.a > got
printf 'nm.a:nm.o:00000000 D d\nnm.a:nm.o:00000000 T f\nnm.a:nm.o:         U g\nnm.a:nm.o:         w w\n' > want
printf 'nm.a:a_rather_long_member_name.o:00000000 %s\n' 'W three' 'T two' >> want
# "three" and "two" are at different offsets
sed 's/00000000 W three/00000004 W three/' want | diff - got
status=0
"$bin/nnm" bad.a 2>/dev/null || status=$?
[ $status = 1 ]
echo "ok nnm"
