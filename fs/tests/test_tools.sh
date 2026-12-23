#!/bin/sh
# End-to-end test of the tools: tree -> image -> tree, disk header, exit codes.
# usage: test_tools.sh <directory with the tools>
set -eu
bin=$1
t=$bin/tools-test
rm -rf "$t"
mkdir -p "$t/src/bin" "$t/src/empty" "$t/src/a/b/c"
fail() { echo "tools: $1"; exit 1; }
status() { want=$1; shift; r=0; "$@" >"$t/out" 2>&1 || r=$?; [ "$r" = "$want" ] || { cat "$t/out"; fail "exit $r, expected $want: $*"; }; }

cp "$bin"/mkfs.n2fs "$t/src/bin/mkfs"
printf hello >"$t/src/a/b/c/hello"
: >"$t/src/a/zero"
head -c 6000000 /dev/urandom >"$t/src/a/big"
ln -s ../bin/mkfs "$t/src/a/link"
chmod 600 "$t/src/a/zero"

status 0 "$bin/mkfs.n2fs" -s 20M -d "$t/src" "$t/img"
status 0 "$bin/fsck.n2fs" -v "$t/img"
status 0 "$bin/n2fs-tool" "$t/img" extract / "$t/dst"
diff -r --no-dereference "$t/src" "$t/dst" || fail "the tree changed"
[ "$(stat -c %a "$t/dst/a/zero")" = 600 ] || fail "mode lost"
[ "$("$bin/n2fs-tool" "$t/img" cat /a/b/c/hello)" = hello ] || fail "cat"

# Reproducible, also on top of an old image.
cp "$t/img" "$t/old"
status 0 "$bin/mkfs.n2fs" -s 20M -d "$t/src" "$t/img2"
cmp "$t/img" "$t/img2" || fail "not reproducible"
status 0 "$bin/mkfs.n2fs" -d "$t/src" "$t/old"
status 0 "$bin/fsck.n2fs" "$t/old"

# Region given by options, and by the disk header (fs_sector 16384).
status 0 "$bin/mkfs.n2fs" -o 8M -s 32768s -d "$t/src" "$t/disk"
{ printf 'N2DDISK1'; printf '\010\0\0\0\0\0\0\0\0\100\0\0\0\200\0\0\0\0\0\0'; } | dd of="$t/disk" conv=notrunc status=none
status 0 "$bin/fsck.n2fs" "$t/disk"
status 0 "$bin/fsck.n2fs" -o 16384s -s 16M "$t/disk"
status 0 "$bin/n2fs-tool" "$t/disk" ls -R /
grep -q 'a/link -> ../bin/mkfs' "$t/out" || fail "ls"

# Changing an image.
printf bye >"$t/bye"
status 0 "$bin/n2fs-tool" "$t/disk" put "$t/bye" /a/b/c/hello
[ "$("$bin/n2fs-tool" "$t/disk" cat a/b/c/hello)" = bye ] || fail "put"
status 0 "$bin/n2fs-tool" "$t/disk" mkdir /new
status 0 "$bin/n2fs-tool" "$t/disk" put "$t/src/a" /new/a
status 0 "$bin/n2fs-tool" "$t/disk" rm /a/big
status 8 "$bin/n2fs-tool" "$t/disk" rm /new
status 8 "$bin/n2fs-tool" "$t/disk" cat /nope
status 0 "$bin/n2fs-tool" "$t/disk" stat /new
status 0 "$bin/fsck.n2fs" "$t/disk"

# What fsck -y restores: either superblock, the journal header; nothing else.
sectors=$(($(stat -c %s "$t/img") / 512))
for sector in 0 $((sectors - 8)) 8; do
    cp "$t/img" "$t/hurt"
    printf 'XXXX' | dd of="$t/hurt" bs=1 seek=$((sector * 512)) conv=notrunc status=none
    status 4 "$bin/fsck.n2fs" "$t/hurt"
    status 1 "$bin/fsck.n2fs" -y "$t/hurt"
    cmp "$t/img" "$t/hurt" || [ $sector = 8 ] || fail "sector $sector not restored"
    status 0 "$bin/fsck.n2fs" "$t/hurt"
    status 0 "$bin/fsck.n2fs" -y "$t/hurt"
done
rm -rf "$t/dst"
status 0 "$bin/n2fs-tool" "$t/hurt" extract / "$t/dst"
diff -r --no-dereference "$t/src" "$t/dst" || fail "the tree changed"

# Damage is reported; too small a region is refused.
printf 'XXXX' | dd of="$t/img" bs=1 seek=0 conv=notrunc status=none
status 4 "$bin/fsck.n2fs" "$t/img"
status 8 "$bin/fsck.n2fs" "$t/missing"
status 8 "$bin/mkfs.n2fs" -s 100K "$t/tiny"
status 8 "$bin/mkfs.n2fs" -s 5M -d "$t/src" "$t/small"
rm -rf "$t"
echo "tools: all passed"
