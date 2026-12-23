#!/bin/bash
# Interop matrix {GNU as, nas} x {GNU ld, nld} x {GNU ar, nar} on real programs,
# run under qemu-riscv32 (tools/dk cc/ld/tests/interop.sh).
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for d in ../as . ../ar; do make -s -C $d all OUT="$tmp/bin" CC=gcc; done

arch="-march=rv32ima_zicsr_zifencei -mabi=ilp32"
cc="riscv64-unknown-elf-gcc $arch -mno-relax -ffreestanding -fno-tree-loop-distribute-patterns"
libgcc=$(riscv64-unknown-elf-gcc $arch -print-libgcc-file-name)
p=tests/prog

assemble() { # as-name source.s out.o
    if [ "$1" = gnu ]; then
        riscv64-unknown-elf-as $arch -mno-relax "$2" -o "$3"
    else
        "$tmp/bin/nas" "$2" -o "$3"
    fi
}
link() { # ld-name out args...
    local ld=$1 out=$2
    shift 2
    if [ "$ld" = gnu ]; then
        riscv64-unknown-elf-ld -melf32lriscv --no-relax -o "$out" "$@"
    else
        "$tmp/bin/nld" -o "$out" "$@"
    fi
}
archive() { # ar-name out objects...
    local ar=$1
    shift
    if [ "$ar" = gnu ]; then riscv64-unknown-elf-ar rcs "$@"; else "$tmp/bin/nar" rcs "$@"; fi
}

runs=0
for opt in -O0 -O2 -Os "-O2 -g -ffunction-sections -fdata-sections" "-O2 -mcmodel=medany -fcommon"; do
    s=$tmp/s
    rm -rf "$s" && mkdir -p "$s"
    for f in rt print printk p_basic p_multi lib_vec lib_fill p_math; do
        $cc $opt -S $p/$f.c -o "$s/$f.s"
    done
    $cc -E $p/start.S -o "$s/start.s"
    $cc -E $p/p_atomic.S -o "$s/p_atomic.s"
    ref=
    for as in gnu n2d; do
        o=$tmp/o-$as
        rm -rf "$o" && mkdir -p "$o"
        for f in "$s"/*.s; do assemble $as "$f" "$o/$(basename "$f" .s).o"; done
        for ar in gnu n2d; do
            archive $ar "$o/librt-$ar.a" "$o/rt.o" "$o/print.o" "$o/printk.o"
            archive $ar "$o/libm-$ar.a" "$o/lib_vec.o" "$o/lib_fill.o"
            for ld in gnu n2d; do
                result=
                for prog in basic multi math atomic; do
                    case $prog in
                    basic) args="$o/start.o $o/p_basic.o $o/librt-$ar.a" ;;
                    multi) args="$o/start.o $o/p_multi.o -L$o -lm-$ar -lrt-$ar" ;;
                    math) args="$o/start.o $o/p_math.o $o/librt-$ar.a $libgcc" ;;
                    atomic) args="$o/start.o $o/p_atomic.o $o/librt-$ar.a" ;;
                    esac
                    # shellcheck disable=SC2086
                    link $ld "$tmp/$prog.elf" $args
                    status=0
                    out=$(timeout 10 qemu-riscv32 "$tmp/$prog.elf") || status=$?
                    case $status in 124|132|133|134|135|139) false ;; esac || { echo "FAIL $prog $opt as=$as ar=$ar ld=$ld: status $status"; exit 1; }
                    result+="$prog:$status:$out;"
                    runs=$((runs + 1))
                done
                if [ -z "$ref" ]; then
                    ref=$result
                elif [ "$result" != "$ref" ]; then
                    echo "FAIL $opt as=$as ar=$ar ld=$ld differs from GNU"
                    diff <(echo "$ref" | tr ';' '\n') <(echo "$result" | tr ';' '\n') || true
                    exit 1
                fi
                echo "ok $opt as=$as ar=$ar ld=$ld"
            done
        done
    done
    [ "${VERBOSE:-0}" = 0 ] || echo "$ref" | tr ';' '\n'
done
# Segment layout of an nld executable, as GNU readelf sees it.
"$tmp/bin/nas" "$tmp/s/start.s" -o "$tmp/l1.o"
for f in rt print printk p_basic; do "$tmp/bin/nas" "$tmp/s/$f.s" -o "$tmp/$f.o"; done
"$tmp/bin/nld" -o "$tmp/layout.elf" "$tmp/l1.o" "$tmp/p_basic.o" "$tmp/rt.o" "$tmp/print.o" "$tmp/printk.o"
riscv64-unknown-elf-readelf -lW "$tmp/layout.elf" > "$tmp/phdr" 2> "$tmp/phdr.err"
riscv64-unknown-elf-readelf -a "$tmp/layout.elf" > /dev/null 2>> "$tmp/phdr.err"
[ ! -s "$tmp/phdr.err" ] || { echo "FAIL readelf warnings:"; cat "$tmp/phdr.err"; exit 1; }
loads=0
flags=
while read -r type off vaddr paddr _ _ rest; do
    [ "$type" = LOAD ] || continue
    [ $((off % 4096)) = $((vaddr % 4096)) ] && [ $((paddr)) = $((vaddr)) ] ||
        { echo "FAIL segment at $vaddr: offset $off paddr $paddr"; exit 1; }
    flags+="$(echo "${rest% 0x*}" | tr -d ' ');"
    loads=$((loads + 1))
done < "$tmp/phdr"
[ "$loads:$flags" = "3:RE;R;RW;" ] || { echo "FAIL segments $loads:$flags"; cat "$tmp/phdr"; exit 1; }
echo "ok nld PT_LOAD: RX, R, RW; offset = vaddr mod page; paddr = vaddr"

# Kernel-style link at the RAM base, booted by QEMU without firmware.
"$tmp/bin/nas" $p/virt.S -o "$tmp/virt.o"
"$tmp/bin/nld" -Ttext=0x80000000 -Map="$tmp/virt.map" -o "$tmp/virt.elf" "$tmp/virt.o"
out=$(timeout 10 qemu-system-riscv32 -M virt -cpu rv32 -bios none -nographic -kernel "$tmp/virt.elf" </dev/null)
[ "$(printf %s "$out" | tr -d '\r')" = "virt ok" ] || { echo "FAIL qemu-system virt: $out"; exit 1; }
echo "ok nld -Ttext=0x80000000 boots on qemu-system-riscv32 virt"
echo "ok interop matrix: $runs program runs identical to the GNU reference"
