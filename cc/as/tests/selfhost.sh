#!/bin/bash
# The tools as their own test input (tools/dk cc/as/tests/selfhost.sh):
#  1. nas must match GNU as on the tools' own sources and on Csmith programs;
#  2. the tools built for rv32 (ILP32) and run under qemu-riscv32 must produce
#     byte-identical outputs to the host build, so nothing depends on host sizes.
# The rv32 build uses GCC and GNU ld, so that the only new thing is the size of the types,
# and our libc, the one the tools have on the machine (also built by GCC, in build/target).
# With our compiler, on our kernel: tests/selfhost.
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for d in as ld ar; do make -s -C $d all OUT="$tmp/host" CC=gcc; done

arch="-march=rv32ima_zicsr_zifencei -mabi=ilp32"
cc="riscv64-unknown-elf-gcc $arch -mno-relax --specs=picolibc.specs -std=c99"
gnuas="riscv64-unknown-elf-as $arch -mno-relax"
count=0
compare() {
    $gnuas "$1" -o "$tmp/gnu.o"
    "$tmp/host/nas" "$1" -o "$tmp/n2d.o"
    "$tmp/host/ndis" -c "$tmp/gnu.o" > "$tmp/gnu.dump"
    "$tmp/host/ndis" -c "$tmp/n2d.o" > "$tmp/n2d.dump"
    diff "$tmp/gnu.dump" "$tmp/n2d.dump" > "$tmp/diff" || { echo "FAIL $2"; head -40 "$tmp/diff"; exit 1; }
    count=$((count + 1))
}

sources="as/nas.c as/expr.c as/insn.c as/obj.c as/isa.c as/ndis.c ld/nld.c ld/input.c ld/layout.c ar/nar.c"
for src in $sources; do
    for opt in -O0 -O1 -O2 -O3 -Os; do
        $cc $opt -S $src -o "$tmp/x.s"
        compare "$tmp/x.s" "$src $opt"
    done
done
echo "ok $count compilations of the tools assemble identically to GNU as"

(cd "$tmp" && printf 'integer size = 4\npointer size = 4\n' > platform.info &&
    for seed in $(seq 1 ${SEEDS:-12}); do csmith --seed "$seed" > "r$seed.c"; done)
for seed in $(seq 1 ${SEEDS:-12}); do
    for opt in -O0 -O2; do
        $cc $opt -w -I/usr/include/csmith -S "$tmp/r$seed.c" -o "$tmp/x.s"
        compare "$tmp/x.s" "csmith $seed $opt"
    done
done
echo "ok $count files in total identical, including ${SEEDS:-12} Csmith programs"

make -s -C ../libc TOOLCHAIN=gnu all > "$tmp/libc.log" 2>&1 || { cat "$tmp/libc.log"; exit 1; }
t=../build/target
build() { # tool sources...
    local tool=$1
    shift
    riscv64-unknown-elf-gcc $arch -mno-relax -std=c99 -O2 -Wall -Wextra -Werror -pedantic \
        -ffreestanding -nostdinc -isystem $t/include -nostdlib -static \
        -o "$tmp/$tool.rv32" $t/lib/crt0.o "$@" $t/lib/libc.a $t/lib/librt.a $t/lib/libc.a
}
build nas as/nas.c as/expr.c as/insn.c as/obj.c as/isa.c
build nld ld/nld.c ld/input.c ld/layout.c
build nar ar/nar.c

# QEMU's user mode has Linux's system calls. Ours are the same where these tools need them, except
# for fstatat, which Linux does not have on rv32: nld cannot look at its output there and leaves
# the mode alone, so only the contents are compared (the mode: ld/tests/check.sh and tests/selfhost).
rv32() { timeout 60 qemu-riscv32 "$tmp/$1.rv32" "${@:2}"; }
rv32 nas -o "$tmp/corpus.rv32.o" as/tests/corpus.s
"$tmp/host/nas" -o "$tmp/corpus.host.o" as/tests/corpus.s
cmp "$tmp/corpus.rv32.o" "$tmp/corpus.host.o"
for f in start other member_of_a_library_with_a_long_name unused; do
    "$tmp/host/nas" ld/tests/host/$f.s -o "$tmp/$f.o"
done
(cd "$tmp" &&
    host/nar rcs host.a unused.o member_of_a_library_with_a_long_name.o &&
    timeout 60 qemu-riscv32 ./nar.rv32 rcs rv32.a unused.o member_of_a_library_with_a_long_name.o &&
    cmp host.a rv32.a &&
    host/nld -o host.elf start.o other.o host.a &&
    timeout 60 qemu-riscv32 ./nld.rv32 -o rv32.elf start.o other.o rv32.a &&
    cmp host.elf rv32.elf)
echo "ok rv32-hosted nas, nar and nld produce byte-identical outputs"
