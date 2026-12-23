/* Kernel <-> user binary interface: structures and flag values.
 * Shared by kernel, libc and the emulator's user mode. Part of the contract
 * (docs/contracts/SOFTWARE.md): change only via DECISIONS.md.
 * Plain N2D-C, no dependencies; usable from .S files for the #define part. */
#ifndef N2D_ABI_H
#define N2D_ABI_H

#include <n2d/defs.h>

/* errno: Linux generic values */
#define N2D_EPERM 1
#define N2D_ENOENT 2
#define N2D_ESRCH 3
#define N2D_EINTR 4
#define N2D_EIO 5
#define N2D_ENXIO 6
#define N2D_E2BIG 7
#define N2D_ENOEXEC 8
#define N2D_EBADF 9
#define N2D_ECHILD 10
#define N2D_EAGAIN 11
#define N2D_ENOMEM 12
#define N2D_EACCES 13
#define N2D_EFAULT 14
#define N2D_EBUSY 16
#define N2D_EEXIST 17
#define N2D_EXDEV 18
#define N2D_ENODEV 19
#define N2D_ENOTDIR 20
#define N2D_EISDIR 21
#define N2D_EINVAL 22
#define N2D_ENFILE 23
#define N2D_EMFILE 24
#define N2D_ENOTTY 25
#define N2D_EFBIG 27
#define N2D_ENOSPC 28
#define N2D_ESPIPE 29
#define N2D_EROFS 30
#define N2D_EMLINK 31
#define N2D_EPIPE 32
#define N2D_EDOM 33
#define N2D_ERANGE 34
#define N2D_ENAMETOOLONG 36
#define N2D_ENOSYS 38
#define N2D_ENOTEMPTY 39
#define N2D_ELOOP 40
#define N2D_EILSEQ 84
#define N2D_ENOTSOCK 88
#define N2D_EDESTADDRREQ 89
#define N2D_EMSGSIZE 90
#define N2D_ENOPROTOOPT 92
#define N2D_EPROTONOSUPPORT 93
#define N2D_EOPNOTSUPP 95
#define N2D_EAFNOSUPPORT 97
#define N2D_EADDRINUSE 98
#define N2D_EADDRNOTAVAIL 99
#define N2D_ENETUNREACH 101
#define N2D_ECONNABORTED 103
#define N2D_ECONNRESET 104
#define N2D_ENOBUFS 105
#define N2D_EISCONN 106
#define N2D_ENOTCONN 107
#define N2D_ETIMEDOUT 110
#define N2D_ECONNREFUSED 111
#define N2D_EHOSTUNREACH 113
#define N2D_EALREADY 114
#define N2D_EINPROGRESS 115

/* open flags: Linux generic values */
#define N2D_O_RDONLY 0
#define N2D_O_WRONLY 1
#define N2D_O_RDWR 2
#define N2D_O_ACCMODE 3
#define N2D_O_CREAT 0x40
#define N2D_O_EXCL 0x80
#define N2D_O_TRUNC 0x200
#define N2D_O_APPEND 0x400
#define N2D_O_NONBLOCK 0x800
#define N2D_O_DIRECTORY 0x10000
#define N2D_O_CLOEXEC 0x80000
#define N2D_AT_FDCWD (-100)
#define N2D_AT_REMOVEDIR 0x200

#define N2D_SEEK_SET 0
#define N2D_SEEK_CUR 1
#define N2D_SEEK_END 2

/* fcntl */
#define N2D_F_DUPFD 0
#define N2D_F_GETFD 1
#define N2D_F_SETFD 2
#define N2D_F_GETFL 3
#define N2D_F_SETFL 4
#define N2D_FD_CLOEXEC 1

/* st_mode */
#define N2D_S_IFMT 0170000
#define N2D_S_IFIFO 0010000
#define N2D_S_IFCHR 0020000
#define N2D_S_IFDIR 0040000
#define N2D_S_IFBLK 0060000
#define N2D_S_IFREG 0100000
#define N2D_S_IFLNK 0120000
#define N2D_S_IFSOCK 0140000

/* mmap */
#define N2D_PROT_READ 1
#define N2D_PROT_WRITE 2
#define N2D_PROT_EXEC 4
#define N2D_MAP_SHARED 1
#define N2D_MAP_PRIVATE 2
#define N2D_MAP_FIXED 0x10
#define N2D_MAP_ANONYMOUS 0x20

/* wait4 */
#define N2D_WNOHANG 1
/* status: exited -> (code & 0xff) << 8; killed by signal -> signal number (low 7 bits) */

/* clocks */
#define N2D_CLOCK_REALTIME 0
#define N2D_CLOCK_MONOTONIC 1

/* poll */
#define N2D_POLLIN 1
#define N2D_POLLOUT 4
#define N2D_POLLERR 8
#define N2D_POLLHUP 16
#define N2D_POLLNVAL 32

/* signals: Linux numbering */
#define N2D_SIGHUP 1
#define N2D_SIGINT 2
#define N2D_SIGQUIT 3
#define N2D_SIGILL 4
#define N2D_SIGTRAP 5
#define N2D_SIGABRT 6
#define N2D_SIGBUS 7
#define N2D_SIGFPE 8
#define N2D_SIGKILL 9
#define N2D_SIGUSR1 10
#define N2D_SIGSEGV 11
#define N2D_SIGUSR2 12
#define N2D_SIGPIPE 13
#define N2D_SIGALRM 14
#define N2D_SIGTERM 15
#define N2D_SIGCHLD 17
#define N2D_SIGCONT 18
#define N2D_SIGSTOP 19
#define N2D_SIGTSTP 20
#define N2D_SIGWINCH 28
#define N2D_NSIG 32
#define N2D_SIG_DFL 0
#define N2D_SIG_IGN 1
#define N2D_SIG_BLOCK 0
#define N2D_SIG_UNBLOCK 1
#define N2D_SIG_SETMASK 2

/* sockets */
#define N2D_AF_LOCAL 1
#define N2D_AF_INET 2
#define N2D_SOCK_STREAM 1
#define N2D_SOCK_DGRAM 2
#define N2D_SOL_SOCKET 1
#define N2D_SO_REUSEADDR 2
#define N2D_SO_ERROR 4
#define N2D_IPPROTO_TCP 6
#define N2D_IPPROTO_UDP 17
#define N2D_TCP_NODELAY 1
#define N2D_SHUT_RD 0
#define N2D_SHUT_WR 1
#define N2D_SHUT_RDWR 2

/* tty mode flags (N2D_IOC_TTY_SETMODE) */
#define N2D_TTY_RAW 1
#define N2D_TTY_NOECHO 2

#ifndef __ASSEMBLER__

struct n2d_timespec {      /* 16 bytes */
    long long tv_sec;
    int tv_nsec;
    int pad_;
};

struct n2d_stat {          /* 64 bytes */
    unsigned int st_dev;
    unsigned int st_ino;
    unsigned int st_mode;
    unsigned int st_nlink;
    unsigned int st_uid;
    unsigned int st_gid;
    unsigned int st_rdev;
    unsigned int st_size;
    unsigned int st_blksize;
    unsigned int st_blocks;   /* 512-byte units */
    long long st_atime_sec;
    long long st_mtime_sec;
    long long st_ctime_sec;
};

struct n2d_statfs {        /* 24 bytes */
    unsigned int f_bsize;
    unsigned int f_blocks;    /* in f_bsize units */
    unsigned int f_bfree;
    unsigned int f_files;     /* inodes; 0 where there is no fixed number */
    unsigned int f_ffree;
    unsigned int f_namemax;
};

struct n2d_procinfo {      /* 40 bytes */
    int pid;
    int ppid;
    unsigned int state;       /* N2D_PS_* */
    unsigned int pages;       /* resident 4 KiB pages */
    unsigned long long ticks; /* CPU time, in timebase ticks */
    char name[16];
};

struct n2d_dirent {        /* variable length, d_reclen is a multiple of 8 */
    unsigned int d_ino;
    unsigned short d_reclen;
    unsigned char d_type;     /* st_mode >> 12 */
    char d_name[1];           /* NUL-terminated */
};

struct n2d_pollfd {
    int fd;
    short events;
    short revents;
};

struct n2d_sigaction {
    void (*handler)(int);     /* or N2D_SIG_DFL / N2D_SIG_IGN */
    unsigned int mask;        /* bit (sig-1) */
    unsigned int flags;       /* 0 in v1 */
    void (*restorer)(void);   /* user stub that calls sigreturn */
};

struct n2d_utsname {
    char sysname[32];
    char nodename[32];
    char release[32];
    char version[32];
    char machine[32];
};

struct n2d_in_addr { unsigned int s_addr; };          /* network byte order */
struct n2d_sockaddr_in {    /* 16 bytes */
    unsigned short sin_family;
    unsigned short sin_port;  /* network byte order */
    struct n2d_in_addr sin_addr;
    unsigned char sin_zero[8];
};

struct n2d_sockaddr_un {    /* 32 bytes; names are not files */
    unsigned short sun_family;
    char sun_path[30];        /* NUL-terminated, not empty */
};

#endif /* __ASSEMBLER__ */
#endif
