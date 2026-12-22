#!/bin/bash
# The tools as their own test input (tools/dk cc/as/tests/selfhost.sh):
#  1. nas must match GNU as on the tools' own sources and on Csmith programs;
#  2. the tools built for rv32 (ILP32) and run under qemu-riscv32 must produce
#     byte-identical outputs to the host build, so nothing depends on host sizes.
# The rv32 build uses GCC, GNU ld and picolibc until ncc and our libc exist.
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

cat > "$tmp/start.S" <<'EOS'
    .section .init
    .globl _start
_start:
    la tp, __tls_base
    lw s0, 0(sp)
    addi s1, sp, 4
    call __libc_init_array
    mv a0, s0
    mv a1, s1
    call main
    call exit
EOS
# picolibc's heap would lie outside the loaded segments: serve it from .bss.
cat > "$tmp/sbrk.c" <<'EOS'
#include <stddef.h>
void *sbrk(ptrdiff_t n);
static long long heap[6 << 20];
static size_t used;
void *sbrk(ptrdiff_t n)
{
    char *p = (char *)heap + used;
    if (n > 0 && (size_t)n > sizeof heap - used)
        return (void *)-1;
    used += (size_t)n;
    return p;
}
EOS
build() { # tool sources...
    local tool=$1
    shift
    $cc -O2 -Wall -Wextra -Werror -pedantic --oslib=semihost -nostartfiles \
        -Wl,--defsym=__flash=0x10000000,--defsym=__flash_size=4M \
        -Wl,--defsym=__ram=0x20000000,--defsym=__ram_size=64M \
        -o "$tmp/$tool.rv32" "$tmp/start.S" "$tmp/sbrk.c" "$@"
}
build nas as/nas.c as/expr.c as/insn.c as/obj.c as/isa.c
build nld ld/nld.c ld/input.c ld/layout.c
build nar ar/nar.c

# Semihosting passes the command line through -append-like argv under qemu-user.
rv32() { timeout 60 qemu-riscv32 "$tmp/$1.rv32" "${@:2}"; }
rv32 nas -o "$tmp/corpus.rv32.o" as/tests/corpus.s
"$tmp/host/nas" -o "$tmp/corpus.host.o" as/tests/corpus.s
cmp "$tmp/corpus.rv32.o" "$tmp/corpus.host.o"
for f in start other member_of_a_library_with_a_long_name unused; do
    "$tmp/host/nas" ld/tests/host/$f.s -o "$tmp/$f.o"
done
(cd "$tmp" &&
    host/nar rcs host.a unused.o member_of_a_library_with_a_long_name.o &&
    timeout 60 qemu-riscv32 ./nar.rv32 rcs rv32.a unused.o member_of_a_library_with_a_long_name.o 2>/dev/null &&
    cmp host.a rv32.a &&
    host/nld -o host.elf start.o other.o host.a &&
    timeout 60 qemu-riscv32 ./nld.rv32 -o rv32.elf start.o other.o rv32.a &&
    cmp host.elf rv32.elf)
echo "ok rv32-hosted nas, nar and nld produce byte-identical outputs"
