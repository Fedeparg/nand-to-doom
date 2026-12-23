# Runs inside the machine, in a copy of this directory: prints what `expected` holds.
ncc -o hello hello.c || exit 1
./hello a b
for opt in -O0 -O1 -O2; do
    make OPT=$opt >log 2>&1 || { cat log; exit 1; }
    ./table >out.$opt || exit 1
    rm -f table *.o *.a
done
cmp out.-O0 out.-O1 && cmp out.-O1 out.-O2 && cat out.-O2
ncc -c bad.c 2>/dev/null
echo "diagnostic: $?"
[ -z "$(ls -a | grep '\.ncc')" ] && echo "no temporaries left"
exit 0
