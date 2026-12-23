#!/bin/sh
# Host-only tests of nld (run results are covered by interop.sh). Usage: check.sh <bindir>
set -e
bin=$1
dir=$(cd "$(dirname "$0")" && pwd)/host
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

for f in start other member_of_a_library_with_a_long_name unused; do
    "$bin/nas" "$dir/$f.s" -o "$tmp/$f.o"
done
cd "$tmp"
"$bin/nar" rcs libx.a unused.o member_of_a_library_with_a_long_name.o
"$bin/nld" -o out.elf -Map=out.map start.o other.o -L. -lx
"$bin/ndis" out.elf > out.dis
# Regenerate with: UPDATE=1 (only after interop.sh passes).
if [ -n "$UPDATE" ]; then cp out.dis "$dir/out.dis"; cp out.map "$dir/out.map"; fi
diff "$dir/out.dis" out.dis
sed 's|/tmp/[^ ]*/||' out.map | diff "$dir/out.map" -
echo "ok nld link matches the recorded layout and relocations"

"$bin/nld" -o again.elf start.o other.o -L . -l x
cmp out.elf again.elf
"$bin/nld" -e func -Ttext 0x80000000 -o k.elf other.o
"$bin/ndis" k.elf | grep -q '^80000000:'
echo "ok nld is deterministic; -e and -Ttext"

# Executables are mode 0755, new or not.
[ "$(stat -c %a out.elf)" = 755 ]
: > old.elf
chmod 600 old.elf
"$bin/nld" -o old.elf start.o other.o -L. -lx
[ "$(stat -c %a old.elf)" = 755 ]
"$bin/nld" -o /dev/null start.o other.o -L. -lx
echo "ok nld output is executable"

# Must fail: diagnostic, exit status 1, no output file.
fails() {
    what=$1
    shift
    rm -f bad.elf
    status=0
    "$bin/nld" -o bad.elf "$@" 2> err || status=$?
    if [ "$status" != 1 ] || [ -e bad.elf ] || ! grep -q "$what" err; then
        echo "FAIL (status $status): $*"
        cat err
        exit 1
    fi
}
printf '.text\n.globl _start\n_start: call nowhere\n' > undef.s
printf '.text\n.zero 8000\n.globl func\nfunc: ret\n' > farfunc.s
printf '.text\n.globl func\nfunc: ret\n' > dup.s
printf '.text\n.globl _start\n_start: jal func\n.zero 0x100000\n' > jrange.s
for f in undef farfunc dup jrange; do "$bin/nas" $f.s -o $f.o; done
fails "undefined reference to \`nowhere'" undef.o
fails "duplicate symbol \`func'" start.o other.o dup.o libx.a
fails "out of range" jrange.o farfunc.o
fails "entry symbol" other.o
fails "cannot read" nothing.o
fails "cannot find -l" start.o -lnothing
printf 'garbage' > junk.o
fails "not an ELF" junk.o
head -c 100 start.o > short.o
fails "malformed" short.o
printf '!<arch>\njunk' > junk.a
fails "malformed archive" junk.a
fails "not a RISC-V relocatable" out.elf
echo "ok nld must-fail cases"
