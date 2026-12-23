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

# Words of an executable at a symbol: words file symbol count
words() {
    python3 -I - "$@" <<'EOP'
import struct, sys
d = open(sys.argv[1], "rb").read()
u32 = lambda o: struct.unpack_from("<I", d, o)[0]
shoff, n = u32(32), struct.unpack_from("<H", d, 48)[0]
secs = [struct.unpack_from("<10I", d, shoff + 40 * i) for i in range(n)]
sym = next(s for s in secs if s[1] == 2)
for o in range(sym[4], sym[4] + sym[5], 16):
    start = secs[sym[6]][4] + u32(o)
    if d[start:d.index(b"\0", start)].decode() == sys.argv[2]:
        a = u32(o + 4)
s = next(s for s in secs if s[1] == 1 and s[3] <= a < s[3] + s[5])
print(*("%08x" % u32(s[4] + a - s[3] + 4 * i) for i in range(int(sys.argv[3]))))
EOP
}
same() { [ "$1" = "$2" ] || { echo "FAIL $3: got $1, want $2"; exit 1; }; }

# %pcrel_lo(label+4) is what GCC emits for the high half of a 64-bit access:
# the addend belongs to the target. The label may also be global.
cat > pcadd.s <<'EOS'
.globl _start, glab
_start:
.LA0: auipc a5, %pcrel_hi(big)
 lw a0, %pcrel_lo(.LA0)(a5)
 lw a1, %pcrel_lo(.LA0+4)(a5)
glab: auipc a4, %pcrel_hi(big+0x7e0)
 sw a2, %pcrel_lo(glab)(a4)
 sw a3, %pcrel_lo(glab+4)(a4)
.data
 .zero 24
.globl big
big: .quad 0
EOS
"$bin/nas" pcadd.s -o pcadd.o
"$bin/nld" pcadd.o -o pcadd.elf
same "$(words pcadd.elf _start 6)" \
    "00001797 0187a503 01c7a583 00001717 7ec72623 7ed72823" "%pcrel_lo with an addend"
echo "ok nld %pcrel_lo: addends and global labels"

# Relocations at one place apply in file order: turn ADD32/SUB32 into SET8/SUB8.
printf '.globl _start\n_start: ret\n.data\n.globl v\nv: .word b-a\n.section .d2,"aw"\na: .zero 5\n.section .d3,"aw"\nb: .word 0\n' > set.s
"$bin/nas" set.s -o set.o
python3 -I - <<'EOP'
import re
d = open("set.o", "rb").read()
m = re.search(rb"\0\0\0\0\x23(...)\0\0\0\0\0\0\0\0\x27(...)", d, re.S)
d = d[:m.start() + 4] + b"\x36" + d[m.start() + 5:m.start() + 16] + b"\x25" + d[m.start() + 17:]
open("set.o", "wb").write(d)
EOP
"$bin/nld" set.o -o set.elf
same "$(words set.elf v 1)" 00000005 "SET8 followed by SUB8"
echo "ok nld applies relocations at one place in file order"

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
printf '.globl _start\n_start: ret\n.comm x,0xfffffff0,4\n.comm y,64,4\n' > bigcomm.s
"$bin/nas" bigcomm.s -o bigcomm.o
fails "does not fit in the address space" bigcomm.o
fails "does not fit in the address space" -Ttext=0xfffffff0 other.o start.o libx.a
sed 's/0x7e0/0x7f0/' pcadd.s > pcover.s
"$bin/nas" pcover.s -o pcover.o
fails "addend does not fit" pcover.o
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
