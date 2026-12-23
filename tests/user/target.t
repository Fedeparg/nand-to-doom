#### executable-script
# the kernel has no chmod: only files that are created executable can run
/home/hello.sh there | head -n 1
cp /bin/echo e && ./e copied
printf 'echo x\n' > t; ./t 2>/dev/null; echo $?
---- output
Hello, there!
copied
126
#### not-found
nosuchprogram 2>/dev/null; echo $?
/etc/motd 2>/dev/null; echo $?
---- output
127
126
#### link-unsupported
echo x > a
ln a b 2>/dev/null; echo $?
ls
---- output
1
a
#### uname
uname
uname -m
---- output
N2D
rv32ima
#### pager-not-a-tty
printf '1\n2\n' | more
printf '3\n' > f; less f
---- output
1
2
3
#### screen
clear | od -c | head -n 1
reset | wc -c
---- output
0000000 033   [   H 033   [   2   J 033   [   3   J
2
#### sync-and-mounts
sync; echo $?
mount-info | head -n 1 | cut -d' ' -f1
---- output
0
/
#### devices
echo gone > /dev/null; wc -c < /dev/null
head -c 4 /dev/zero | od -An -tx1
dd if=/dev/zero of=big bs=4096 count=64 2>/dev/null; wc -c < big
---- output
0
 00 00 00 00
262144
#### large-pipeline
seq 1 20000 | sort -rn | head -n 3
seq 1 20000 | cat | cat | cat | wc -l
---- output
20000
19999
19998
20000
#### jobs-and-signals
sleep 30 &
p=$!
kill $p; wait $p; echo $?
(sleep 1; echo late) & echo early; wait
---- output
143
early
late
#### trap-signal
trap 'echo caught' USR1
kill -USR1 $$
echo after
---- output
caught
after
#### many-processes
i=0
while [ $i -lt 100 ]; do x=$(echo $i | cat); i=$((i+1)); done
echo $x
---- output
99
#### usr-tree
ls /usr/lib
test -f /usr/include/stdio.h; echo $?
---- output
crt0.o
libc.a
librt.a
0
