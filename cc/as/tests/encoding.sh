#!/bin/bash
# nas against GNU as, inside the toolchain image (tools/dk cc/as/tests/encoding.sh).
# Compares section bytes (relocated fields masked), relocations and symbols.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
make -s OUT="$tmp" CC=gcc "$tmp/nas" "$tmp/ndis"

arch="-march=rv32ima_zicsr_zifencei -mabi=ilp32"
gnuas="riscv64-unknown-elf-as $arch -mno-relax"
cc="riscv64-unknown-elf-gcc $arch -mno-relax -ffreestanding"
count=0
compare() {
    $gnuas "$1" -o "$tmp/gnu.o"
    "$tmp/nas" "$1" -o "$tmp/n2d.o"
    "$tmp/ndis" -c "$tmp/gnu.o" > "$tmp/gnu.dump"
    "$tmp/ndis" -c "$tmp/n2d.o" > "$tmp/n2d.dump"
    diff "$tmp/gnu.dump" "$tmp/n2d.dump" > "$tmp/diff" || { echo "FAIL $2"; head -40 "$tmp/diff"; exit 1; }
    count=$((count + 1))
}

compare tests/corpus.s corpus
cmp "$tmp/gnu.dump" tests/corpus.golden || { echo "FAIL: corpus.golden is stale"; exit 1; }

for src in ../ld/tests/prog/*.c; do
    for opt in -O0 -O1 -O2 -O3 -Os "-O2 -ffunction-sections -fdata-sections" "-O2 -mcmodel=medany" "-O2 -fno-section-anchors -msave-restore"; do
        $cc $opt -S "$src" -o "$tmp/x.s"
        compare "$tmp/x.s" "$src $opt"
    done
    # -g: debug sections must assemble; the allocated sections stay identical.
    $cc -O2 -g -S "$src" -o "$tmp/x.s"
    compare "$tmp/x.s" "$src -O2 -g"
done
for src in ../ld/tests/prog/*.S; do
    $cc -E "$src" -o "$tmp/x.s"
    compare "$tmp/x.s" "$src"
done
echo "ok $count files identical to GNU as (bytes, relocations, symbols)"
