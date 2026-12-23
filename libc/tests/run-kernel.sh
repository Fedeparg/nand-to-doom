#!/bin/sh
# Boot a kernel whose init is the POSIX test; init's status halts the machine.
# usage: run-kernel.sh "MACHINE" KERNEL.elf
# MACHINE: command that boots the kernel named by its last argument
log=$2.log
timeout 60 $1 "$2" < /dev/null > "$log" 2>&1
status=$?
if [ "$status" = 0 ] && tr -d '\r' < "$log" | grep -qx 'posix ok'; then
    echo "kernel: posix test passed"
else
    echo "kernel: FAIL, status $status"
    tail -30 "$log"
    exit 1
fi
