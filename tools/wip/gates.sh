cd /home/fede/dev/nand-to-doom/.claude/worktrees/agent-ac0ce87a3dd511d63
L=$PWD/build/logs5
mkdir -p $L
unset TOOLCHAIN
s() { n=$1; shift; t=$SECONDS; "$@" > $L/$n.log 2>&1; echo "$n exit $? in $((SECONDS-t)) s" | tee -a $L/SUMMARY; }
case $1 in
a) s cargo cargo build --release -p n2d-emu -p chip-tb
   s cc make -s -C cc check; s libccheck make -s -C libc check
   s libctarget make -s -C libc user-test kernel-test
   s rt make -s -C libc/rt test; s math make -s -C libc/math check
   s kernel make -s -C kernel test; s desktop make -s -C desktop test; s user make -s -C user test; s fstarget make -s -C fs target-test;;
b) s image make -s image; s e2e tests/e2e/run; s e2edoom tests/e2e/doom; s webtest web/test/run
   s doomcheck make -s -C ports/doom check
   s skeleton env GATE_CYCLES=500000 tests/skeleton/run;;
c) s gfs0 make -s TOOLCHAIN=gnu -C fs target; s compare tests/toolchains/run; s kqemu make -s -C kernel qemu-check; s libcqemu make -s -C libc qemu-test;;
d) s fscheck make -s -C fs check; s netcheck make -s -C net check
   export TOOLCHAIN=gnu; s gkernel make -s -C kernel check; s glibc make -s -C libc user-test kernel-test
   s guser make -s -C user test; s grt make -s -C libc/rt check; s gfs make -s -C fs target-test;;
e) s doomfull make -s -C ports/doom test;;
f) s check make -s check;;
esac
