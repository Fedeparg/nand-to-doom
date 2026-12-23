#!/bin/sh
# Host-only tests of nas and ndis. Usage: check.sh <bindir>
set -e
bin=$1
dir=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Encoding: identical to what GNU as produced for the corpus (see encoding.sh).
"$bin/nas" "$dir/corpus.s" -o "$tmp/corpus.o"
"$bin/ndis" -c "$tmp/corpus.o" > "$tmp/corpus.dump"
diff "$dir/corpus.golden" "$tmp/corpus.dump" > "$tmp/diff" || { head -40 "$tmp/diff"; echo "FAIL encoding"; exit 1; }
echo "ok nas encoding corpus"

# Round trip: every word disassembles to text that assembles back to the same word.
"$bin/nas" "$dir/roundtrip.s" -o "$tmp/r1.o"
"$bin/ndis" -s "$tmp/r1.o" > "$tmp/r1.s"
"$bin/nas" "$tmp/r1.s" -o "$tmp/r2.o"
"$bin/ndis" -s "$tmp/r2.o" > "$tmp/r2.s"
cmp "$tmp/r1.s" "$tmp/r2.s"
"$bin/ndis" -c "$tmp/r1.o" | grep -v '^sym ' > "$tmp/r1.dump"
"$bin/ndis" -c "$tmp/r2.o" | grep -v '^sym ' > "$tmp/r2.dump"
cmp "$tmp/r1.dump" "$tmp/r2.dump"
echo "ok ndis round trip"

# Deterministic output.
"$bin/nas" "$dir/corpus.s" -o "$tmp/again.o"
cmp "$tmp/corpus.o" "$tmp/again.o"

# Relocations under their instructions.
printf '.text\nf: call g\n lui a0, %%hi(d+4)\n.data\nd: .word 1\n' > "$tmp/rel.s"
"$bin/nas" "$tmp/rel.s" -o "$tmp/rel.o"
[ "$("$bin/ndis" -dr "$tmp/rel.o" | grep -c 'R_RISCV_\(CALL\|CALL_PLT\).g$\|R_RISCV_HI20.d+0x4$')" = 2 ]
echo "ok ndis -dr"

# "//" comments are accepted like "#" ones (GNU as for RISC-V takes only "#").
printf 'x: addi a0, a0, 1 // one\n// two\n  nop//three\n.data\n.asciz "//kept" // four\n' > "$tmp/slash.s"
printf 'x: addi a0, a0, 1 # one\n# two\n  nop#three\n.data\n.asciz "//kept" # four\n' > "$tmp/hash.s"
"$bin/nas" "$tmp/slash.s" -o "$tmp/slash.o"
"$bin/nas" "$tmp/hash.s" -o "$tmp/hash.o"
cmp "$tmp/slash.o" "$tmp/hash.o"
echo "ok nas // comments"

# Two sources that must give the same object.
same() {
    printf '%b\n' "$1" > "$tmp/one.s"
    printf '%b\n' "$2" > "$tmp/two.s"
    "$bin/nas" "$tmp/one.s" -o "$tmp/one.o"
    "$bin/nas" "$tmp/two.s" -o "$tmp/two.o"
    "$bin/ndis" -c "$tmp/one.o" | grep -v '^sym ' > "$tmp/one.dump"
    "$bin/ndis" -c "$tmp/two.o" | grep -v '^sym ' > "$tmp/two.dump"
    diff "$tmp/one.dump" "$tmp/two.dump" || { echo "FAIL not the same: $1"; exit 1; }
}
# Expected values are GNU as's.
same '.equ B, 0x80000000\nli t0, B>>12\nli t1, (B>0)\n.quad B, B/2' \
     'li t0, 0x80000\nli t1, -1\n.quad 0x80000000, 0x40000000'
echo "ok nas .equ values are 64 bits wide"
same '.word 3 == 1 + 2, 1 < 2 + 5, 1 + 1 == 2 | 4, 1 == 2 == 0' '.word -1, -1, 0, -1'
echo "ok nas comparisons bind less than + and -"
same '.set i, 0\n.word i\n.set i, i+1\n.word i\n.set i, i+1\n.word i' '.word 0, 1, 2'
echo "ok nas .set redefinition"
same 'a: auipc a4, %pcrel_hi(.Lx)\nlw a2, %pcrel_lo(a)(a4)\nlw a3, %pcrel_lo(a+4)(a4)\n.Lx: .word 1, 2' \
     'auipc a4, 0\nlw a2, 12(a4)\nlw a3, 16(a4)\n.word 1, 2'
echo "ok nas %pcrel_lo with an addend"

# Must fail: a diagnostic, exit status 1 and no output file.
fails() {
    printf '%b\n' "$1" > "$tmp/bad.s"
    rm -f "$tmp/bad.o"
    status=0
    "$bin/nas" "$tmp/bad.s" -o "$tmp/bad.o" 2> "$tmp/err" || status=$?
    if [ "$status" != 1 ] || [ ! -s "$tmp/err" ] || [ -e "$tmp/bad.o" ]; then
        echo "FAIL (status $status): $1"
        cat "$tmp/err"
        exit 1
    fi
}
fails 'frob a0, a1'
fails 'add a0, a1'
fails 'add a0, a1, q7'
fails 'addi a0, a1, 2048'
fails 'addi a0, a1, -2049'
fails 'addi a0, a1, sym'
fails 'slli a0, a1, 32'
fails 'lui a0, 0x100000'
fails 'lui a0, -1'
fails 'li a0, 0x100000000'
fails 'li a0, later\n.equ later, 1'
fails 'lw a0, 100'
fails 'sw a0, sym'
fails 'lw a0, 0(q1)'
fails 'csrr a0, nosuchcsr'
fails 'csrwi mstatus, 32'
fails 'csrr a0, 0x1000'
fails 'x:\nx:'
fails '.equ y, 1\ny:'
fails 'j 9f'
fails 'j 9b'
fails 'j .Lnowhere'
fails '.word (1'
fails '.word 1/0'
fails '.ascii "abc'
fails '.frobnicate'
fails '.section .t,"q"'
fails '.bss\n.word 1'
fails '.bss\nnop'
fails 'fence rw'
fails 'lr.w a0, 4(a1)'
fails 'jal a0, 1234567'
fails ': nop'
fails '.align 40'
fails '.zero -1'
fails '.Lx: .zero 2000000\nj .Lx'
echo "ok nas must-fail cases"
