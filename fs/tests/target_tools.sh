#!/bin/sh
# The tools built for our system against the ones of the host, on image files.
# usage: target_tools.sh HOSTBIN TARGETBIN "RUNNER"
set -eu
host=$1
target=$2
run=$3
t=$target/test
rm -rf "$t"
mkdir -p "$t/src/dir"
printf 'some text\n' > "$t/src/dir/file"
head -c 300000 /dev/urandom > "$t/src/random"

"$host/mkfs.n2fs" -s 2M -d "$t/src" "$t/a.img"
$run "$target/fsck.n2fs" "$t/a.img"
$run "$target/n2fs-tool" "$t/a.img" cat /random > "$t/random"
cmp "$t/src/random" "$t/random"

"$host/mkfs.n2fs" -s 2M "$t/b.img" > /dev/null
$run "$target/mkfs.n2fs" -s 2M "$t/c.img" > /dev/null
cmp "$t/b.img" "$t/c.img"
"$host/fsck.n2fs" "$t/c.img"
echo "target tools: ok"
