/* One stub per system call of contracts/n2d.def. Arguments are already in
   a0..a5; the number goes in a7. */
#include <n2d/defs.h>

    .text
    .align 2

    .globl __sys_getcwd
    .type __sys_getcwd, @function
__sys_getcwd:
    li a7, SYS_getcwd
    j __syscall_tail
    .size __sys_getcwd, . - __sys_getcwd

    .globl __sys_dup
    .type __sys_dup, @function
__sys_dup:
    li a7, SYS_dup
    j __syscall_tail
    .size __sys_dup, . - __sys_dup

    .globl __sys_dup3
    .type __sys_dup3, @function
__sys_dup3:
    li a7, SYS_dup3
    j __syscall_tail
    .size __sys_dup3, . - __sys_dup3

    .globl __sys_fcntl
    .type __sys_fcntl, @function
__sys_fcntl:
    li a7, SYS_fcntl
    j __syscall_tail
    .size __sys_fcntl, . - __sys_fcntl

    .globl __sys_ioctl
    .type __sys_ioctl, @function
__sys_ioctl:
    li a7, SYS_ioctl
    j __syscall_tail
    .size __sys_ioctl, . - __sys_ioctl

    .globl __sys_mkdirat
    .type __sys_mkdirat, @function
__sys_mkdirat:
    li a7, SYS_mkdirat
    j __syscall_tail
    .size __sys_mkdirat, . - __sys_mkdirat

    .globl __sys_unlinkat
    .type __sys_unlinkat, @function
__sys_unlinkat:
    li a7, SYS_unlinkat
    j __syscall_tail
    .size __sys_unlinkat, . - __sys_unlinkat

    .globl __sys_renameat
    .type __sys_renameat, @function
__sys_renameat:
    li a7, SYS_renameat
    j __syscall_tail
    .size __sys_renameat, . - __sys_renameat

    .globl __sys_ftruncate
    .type __sys_ftruncate, @function
__sys_ftruncate:
    li a7, SYS_ftruncate
    j __syscall_tail
    .size __sys_ftruncate, . - __sys_ftruncate

    .globl __sys_chdir
    .type __sys_chdir, @function
__sys_chdir:
    li a7, SYS_chdir
    j __syscall_tail
    .size __sys_chdir, . - __sys_chdir

    .globl __sys_openat
    .type __sys_openat, @function
__sys_openat:
    li a7, SYS_openat
    j __syscall_tail
    .size __sys_openat, . - __sys_openat

    .globl __sys_close
    .type __sys_close, @function
__sys_close:
    li a7, SYS_close
    j __syscall_tail
    .size __sys_close, . - __sys_close

    .globl __sys_pipe2
    .type __sys_pipe2, @function
__sys_pipe2:
    li a7, SYS_pipe2
    j __syscall_tail
    .size __sys_pipe2, . - __sys_pipe2

    .globl __sys_getdents64
    .type __sys_getdents64, @function
__sys_getdents64:
    li a7, SYS_getdents64
    j __syscall_tail
    .size __sys_getdents64, . - __sys_getdents64

    .globl __sys_lseek
    .type __sys_lseek, @function
__sys_lseek:
    li a7, SYS_lseek
    j __syscall_tail
    .size __sys_lseek, . - __sys_lseek

    .globl __sys_read
    .type __sys_read, @function
__sys_read:
    li a7, SYS_read
    j __syscall_tail
    .size __sys_read, . - __sys_read

    .globl __sys_write
    .type __sys_write, @function
__sys_write:
    li a7, SYS_write
    j __syscall_tail
    .size __sys_write, . - __sys_write

    .globl __sys_fstatat
    .type __sys_fstatat, @function
__sys_fstatat:
    li a7, SYS_fstatat
    j __syscall_tail
    .size __sys_fstatat, . - __sys_fstatat

    .globl __sys_fstat
    .type __sys_fstat, @function
__sys_fstat:
    li a7, SYS_fstat
    j __syscall_tail
    .size __sys_fstat, . - __sys_fstat

    .globl __sys_fsync
    .type __sys_fsync, @function
__sys_fsync:
    li a7, SYS_fsync
    j __syscall_tail
    .size __sys_fsync, . - __sys_fsync

    .globl __sys_exit
    .type __sys_exit, @function
__sys_exit:
    li a7, SYS_exit
    j __syscall_tail
    .size __sys_exit, . - __sys_exit

    .globl __sys_exit_group
    .type __sys_exit_group, @function
__sys_exit_group:
    li a7, SYS_exit_group
    j __syscall_tail
    .size __sys_exit_group, . - __sys_exit_group

    .globl __sys_nanosleep
    .type __sys_nanosleep, @function
__sys_nanosleep:
    li a7, SYS_nanosleep
    j __syscall_tail
    .size __sys_nanosleep, . - __sys_nanosleep

    .globl __sys_clock_gettime
    .type __sys_clock_gettime, @function
__sys_clock_gettime:
    li a7, SYS_clock_gettime
    j __syscall_tail
    .size __sys_clock_gettime, . - __sys_clock_gettime

    .globl __sys_kill
    .type __sys_kill, @function
__sys_kill:
    li a7, SYS_kill
    j __syscall_tail
    .size __sys_kill, . - __sys_kill

    .globl __sys_sigaction
    .type __sys_sigaction, @function
__sys_sigaction:
    li a7, SYS_sigaction
    j __syscall_tail
    .size __sys_sigaction, . - __sys_sigaction

    .globl __sys_sigprocmask
    .type __sys_sigprocmask, @function
__sys_sigprocmask:
    li a7, SYS_sigprocmask
    j __syscall_tail
    .size __sys_sigprocmask, . - __sys_sigprocmask

    .globl __sys_sigreturn
    .type __sys_sigreturn, @function
__sys_sigreturn:
    li a7, SYS_sigreturn
    j __syscall_tail
    .size __sys_sigreturn, . - __sys_sigreturn

    .globl __sys_uname
    .type __sys_uname, @function
__sys_uname:
    li a7, SYS_uname
    j __syscall_tail
    .size __sys_uname, . - __sys_uname

    .globl __sys_getpid
    .type __sys_getpid, @function
__sys_getpid:
    li a7, SYS_getpid
    j __syscall_tail
    .size __sys_getpid, . - __sys_getpid

    .globl __sys_getppid
    .type __sys_getppid, @function
__sys_getppid:
    li a7, SYS_getppid
    j __syscall_tail
    .size __sys_getppid, . - __sys_getppid

    .globl __sys_socket
    .type __sys_socket, @function
__sys_socket:
    li a7, SYS_socket
    j __syscall_tail
    .size __sys_socket, . - __sys_socket

    .globl __sys_bind
    .type __sys_bind, @function
__sys_bind:
    li a7, SYS_bind
    j __syscall_tail
    .size __sys_bind, . - __sys_bind

    .globl __sys_listen
    .type __sys_listen, @function
__sys_listen:
    li a7, SYS_listen
    j __syscall_tail
    .size __sys_listen, . - __sys_listen

    .globl __sys_accept
    .type __sys_accept, @function
__sys_accept:
    li a7, SYS_accept
    j __syscall_tail
    .size __sys_accept, . - __sys_accept

    .globl __sys_connect
    .type __sys_connect, @function
__sys_connect:
    li a7, SYS_connect
    j __syscall_tail
    .size __sys_connect, . - __sys_connect

    .globl __sys_getsockname
    .type __sys_getsockname, @function
__sys_getsockname:
    li a7, SYS_getsockname
    j __syscall_tail
    .size __sys_getsockname, . - __sys_getsockname

    .globl __sys_getpeername
    .type __sys_getpeername, @function
__sys_getpeername:
    li a7, SYS_getpeername
    j __syscall_tail
    .size __sys_getpeername, . - __sys_getpeername

    .globl __sys_sendto
    .type __sys_sendto, @function
__sys_sendto:
    li a7, SYS_sendto
    j __syscall_tail
    .size __sys_sendto, . - __sys_sendto

    .globl __sys_recvfrom
    .type __sys_recvfrom, @function
__sys_recvfrom:
    li a7, SYS_recvfrom
    j __syscall_tail
    .size __sys_recvfrom, . - __sys_recvfrom

    .globl __sys_setsockopt
    .type __sys_setsockopt, @function
__sys_setsockopt:
    li a7, SYS_setsockopt
    j __syscall_tail
    .size __sys_setsockopt, . - __sys_setsockopt

    .globl __sys_getsockopt
    .type __sys_getsockopt, @function
__sys_getsockopt:
    li a7, SYS_getsockopt
    j __syscall_tail
    .size __sys_getsockopt, . - __sys_getsockopt

    .globl __sys_shutdown
    .type __sys_shutdown, @function
__sys_shutdown:
    li a7, SYS_shutdown
    j __syscall_tail
    .size __sys_shutdown, . - __sys_shutdown

    .globl __sys_brk
    .type __sys_brk, @function
__sys_brk:
    li a7, SYS_brk
    ecall
    ret
    .size __sys_brk, . - __sys_brk

    .globl __sys_munmap
    .type __sys_munmap, @function
__sys_munmap:
    li a7, SYS_munmap
    j __syscall_tail
    .size __sys_munmap, . - __sys_munmap

    .globl __sys_execve
    .type __sys_execve, @function
__sys_execve:
    li a7, SYS_execve
    j __syscall_tail
    .size __sys_execve, . - __sys_execve

    .globl __sys_mmap
    .type __sys_mmap, @function
__sys_mmap:
    li a7, SYS_mmap
    j __syscall_tail
    .size __sys_mmap, . - __sys_mmap

    .globl __sys_wait4
    .type __sys_wait4, @function
__sys_wait4:
    li a7, SYS_wait4
    j __syscall_tail
    .size __sys_wait4, . - __sys_wait4

    .globl __sys_getrandom
    .type __sys_getrandom, @function
__sys_getrandom:
    li a7, SYS_getrandom
    j __syscall_tail
    .size __sys_getrandom, . - __sys_getrandom

    .globl __sys_fork
    .type __sys_fork, @function
__sys_fork:
    li a7, SYS_fork
    j __syscall_tail
    .size __sys_fork, . - __sys_fork

    .globl __sys_poll
    .type __sys_poll, @function
__sys_poll:
    li a7, SYS_poll
    j __syscall_tail
    .size __sys_poll, . - __sys_poll

    .globl __sys_sync
    .type __sys_sync, @function
__sys_sync:
    li a7, SYS_sync
    j __syscall_tail
    .size __sys_sync, . - __sys_sync

    .globl __sys_reboot
    .type __sys_reboot, @function
__sys_reboot:
    li a7, SYS_reboot
    j __syscall_tail
    .size __sys_reboot, . - __sys_reboot

    .globl __sys_shm_create
    .type __sys_shm_create, @function
__sys_shm_create:
    li a7, SYS_shm_create
    j __syscall_tail
    .size __sys_shm_create, . - __sys_shm_create

    .globl __sys_openpty
    .type __sys_openpty, @function
__sys_openpty:
    li a7, SYS_openpty
    j __syscall_tail
    .size __sys_openpty, . - __sys_openpty

    .globl __sys_linkat
    .type __sys_linkat, @function
__sys_linkat:
    li a7, SYS_linkat
    j __syscall_tail
    .size __sys_linkat, . - __sys_linkat

    .globl __sys_fchmodat
    .type __sys_fchmodat, @function
__sys_fchmodat:
    li a7, SYS_fchmodat
    j __syscall_tail
    .size __sys_fchmodat, . - __sys_fchmodat

    .globl __sys_utimensat
    .type __sys_utimensat, @function
__sys_utimensat:
    li a7, SYS_utimensat
    j __syscall_tail
    .size __sys_utimensat, . - __sys_utimensat

    .globl __sys_statfs
    .type __sys_statfs, @function
__sys_statfs:
    li a7, SYS_statfs
    j __syscall_tail
    .size __sys_statfs, . - __sys_statfs

    .globl __sys_procinfo
    .type __sys_procinfo, @function
__sys_procinfo:
    li a7, SYS_procinfo
    j __syscall_tail
    .size __sys_procinfo, . - __sys_procinfo

/* results -4095..-1 are -errno */
__syscall_tail:
    ecall
    li t0, -4095
    bgeu a0, t0, 1f
    ret
1:
    neg a0, a0
    lui t0, %hi(errno)
    sw a0, %lo(errno)(t0)
    li a0, -1
    ret

/* signal handlers return here */
    .globl __sigreturn
    .type __sigreturn, @function
__sigreturn:
    li a7, SYS_sigreturn
    ecall
    .size __sigreturn, . - __sigreturn
