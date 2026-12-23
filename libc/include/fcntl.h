#ifndef _FCNTL_H
#define _FCNTL_H
#include <n2d/abi.h>
#include <sys/types.h>
#define O_RDONLY N2D_O_RDONLY
#define O_WRONLY N2D_O_WRONLY
#define O_RDWR N2D_O_RDWR
#define O_ACCMODE N2D_O_ACCMODE
#define O_CREAT N2D_O_CREAT
#define O_EXCL N2D_O_EXCL
#define O_TRUNC N2D_O_TRUNC
#define O_APPEND N2D_O_APPEND
#define O_NONBLOCK N2D_O_NONBLOCK
#define O_DIRECTORY N2D_O_DIRECTORY
#define O_CLOEXEC N2D_O_CLOEXEC
#define AT_FDCWD N2D_AT_FDCWD
#define AT_REMOVEDIR N2D_AT_REMOVEDIR
#define F_DUPFD N2D_F_DUPFD
#define F_GETFD N2D_F_GETFD
#define F_SETFD N2D_F_SETFD
#define F_GETFL N2D_F_GETFL
#define F_SETFL N2D_F_SETFL
#define FD_CLOEXEC N2D_FD_CLOEXEC
int open(const char *path, int flags, ...);
int openat(int dirfd, const char *path, int flags, ...);
int creat(const char *path, mode_t mode);
int fcntl(int fd, int cmd, ...);
#endif
