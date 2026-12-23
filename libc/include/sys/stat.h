#ifndef _SYS_STAT_H
#define _SYS_STAT_H
#include <n2d/abi.h>
#include <sys/types.h>
#include <time.h>
struct stat {               /* same layout as struct n2d_stat */
    dev_t st_dev;
    ino_t st_ino;
    mode_t st_mode;
    nlink_t st_nlink;
    uid_t st_uid;
    gid_t st_gid;
    dev_t st_rdev;
    unsigned int st_size;
    blksize_t st_blksize;
    blkcnt_t st_blocks;
    long long st_atime;
    long long st_mtime;
    long long st_ctime;
};
#define S_IFMT N2D_S_IFMT
#define S_IFIFO N2D_S_IFIFO
#define S_IFCHR N2D_S_IFCHR
#define S_IFDIR N2D_S_IFDIR
#define S_IFBLK N2D_S_IFBLK
#define S_IFREG N2D_S_IFREG
#define S_IFLNK N2D_S_IFLNK
#define S_IFSOCK N2D_S_IFSOCK
#define S_ISFIFO(m) (((m) & S_IFMT) == S_IFIFO)
#define S_ISCHR(m) (((m) & S_IFMT) == S_IFCHR)
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#define S_ISBLK(m) (((m) & S_IFMT) == S_IFBLK)
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#define S_ISLNK(m) (((m) & S_IFMT) == S_IFLNK)
#define S_ISSOCK(m) (((m) & S_IFMT) == S_IFSOCK)
#define S_IRWXU 0700
#define S_IRUSR 0400
#define S_IWUSR 0200
#define S_IXUSR 0100
#define S_IRWXG 070
#define S_IRGRP 040
#define S_IWGRP 020
#define S_IXGRP 010
#define S_IRWXO 07
#define S_IROTH 04
#define S_IWOTH 02
#define S_IXOTH 01
int stat(const char *path, struct stat *st);
int lstat(const char *path, struct stat *st);
int fstat(int fd, struct stat *st);
int fstatat(int dirfd, const char *path, struct stat *st, int flags);
int mkdir(const char *path, mode_t mode);
int mkdirat(int dirfd, const char *path, mode_t mode);
int chmod(const char *path, mode_t mode);
int fchmodat(int dirfd, const char *path, mode_t mode, int flags);
#define UTIME_NOW N2D_UTIME_NOW
#define UTIME_OMIT N2D_UTIME_OMIT
int utimensat(int dirfd, const char *path, const struct timespec times[2], int flags);
int futimens(int fd, const struct timespec times[2]);
#endif
