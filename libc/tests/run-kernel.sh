#!/bin/sh
# Boot a kernel whose init is the POSIX test; init's status halts the machine.
# usage: run-kernel.sh KERNEL.elf
log=$1.log
timeout 60 qemu-system-riscv32 -M virt -cpu rv32,pmp=off,sstc=on -m 128M -bios none \
    -display none -monitor none -chardev stdio,id=c,signal=off -serial chardev:c \
    -kernel "$1" < /dev/null > "$log" 2>&1
status=$?
if [ "$status" = 0 ] && tr -d '\r' < "$log" | grep -qx 'posix ok'; then
    echo "kernel: posix test passed"
else
    echo "kernel: FAIL, status $status"
    tail -30 "$log"
    exit 1
fi
