#!/bin/sh
# Run each test program under qemu-riscv32 and compare stdout and exit status
# with tests/target/NAME.out and NAME.status (default 0). NAME.in feeds stdin.
# usage (from libc/): run-qemu.sh BUILDDIR NAME...
dir=$1
shift
src=tests/target
pass=0
fail=0
for t in "$@"; do
    in=/dev/null
    [ -f "$src/$t.in" ] && in=$src/$t.in
    want=0
    [ -f "$src/$t.status" ] && want=$(cat "$src/$t.status")
    # fixed environment and arguments, checked by the "start" test
    timeout 20 qemu-riscv32 -E N2D_TEST=hello "$dir/$t" one "two words" "$dir" \
        < "$in" > "$dir/$t.actual" 2> "$dir/$t.stderr"
    got=$?
    if [ "$got" = "$want" ] && cmp -s "$src/$t.out" "$dir/$t.actual"; then
        pass=$((pass + 1))
    else
        fail=$((fail + 1))
        echo "FAIL $t: exit $got (want $want)"
        diff "$src/$t.out" "$dir/$t.actual" | head -20
        head -5 "$dir/$t.stderr"
    fi
done
echo "qemu: $pass passed, $fail failed"
[ "$fail" = 0 ]
