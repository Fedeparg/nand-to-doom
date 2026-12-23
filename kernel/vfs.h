/* Virtual file system: see kernel/docs/VFS.md for the contract with file systems. */
#ifndef K_VFS_H
#define K_VFS_H

#include "kernel.h"

#define NAME_MAX_ 255
#define PATH_MAX_ 1024

struct inode;
struct proc;

struct vdirent {
    u32 ino;
    u32 mode;                   /* only the N2D_S_IFMT bits matter */
    char name[NAME_MAX_ + 1];
};

struct super;

/* What a file system provides. All buffers are kernel memory. Errors are
 * negative N2D_E*. Names are (pointer, length), not terminated, already
 * validated: never empty, ".", ".." or containing '/'. */
struct fsops {
    const char *name;
    int (*load)(struct inode *ip);
    void (*evict)(struct inode *ip);
    int (*lookup)(struct inode *dir, const char *name, u32 len, u32 *ino);
    int (*create)(struct inode *dir, const char *name, u32 len, u32 mode, u32 *ino);
    int (*unlink)(struct inode *dir, const char *name, u32 len, struct inode *victim);
    int (*rename)(struct inode *odir, const char *oname, u32 olen,
                  struct inode *ndir, const char *nname, u32 nlen,
                  struct inode *moved, struct inode *victim);
    int (*readdir)(struct inode *dir, u32 *cookie, struct vdirent *de);
    int (*read)(struct inode *ip, u32 off, void *buf, u32 n);
    int (*write)(struct inode *ip, u32 off, const void *buf, u32 n);
    int (*truncate)(struct inode *ip, u32 size);
    int (*sync)(struct super *sb, struct inode *ip);
    /* optional: NULL gives EPERM; a NULL statfs leaves the counts at zero */
    int (*link)(struct inode *dir, const char *name, u32 len, struct inode *target);
    int (*setattr)(struct inode *ip, u32 mask, u32 mode, s64 atime, s64 mtime);
    int (*statfs)(struct super *sb, struct n2d_statfs *out);
};

#define ATTR_MODE 1u            /* permission bits */
#define ATTR_ATIME 8u
#define ATTR_MTIME 16u

struct super {
    const struct fsops *ops;
    void *priv;
    u32 dev;                    /* st_dev, assigned by vfs_mount */
    u32 root_ino;
    int readonly;
    int counts_blocks;          /* keeps inode.blocks; otherwise st_blocks follows from the size */
    struct inode *root;
};

struct inode {
    struct super *sb;
    u32 ino;
    u32 ref;
    u32 mode, nlink, size;
    u32 blocks;                 /* of 512 bytes, see counts_blocks */
    u32 rdev;                   /* character/block devices: index into the device table */
    s64 atime, mtime, ctime;
    void *priv;                 /* for the file system */

    /* VFS private */
    struct inode *hnext;
    struct inode *mounted;      /* root of the file system mounted on this directory */
    struct inode *parent;       /* directories other than "/": holds a reference */
    char *name;                 /* directories: name in parent */
};

struct file;

/* Operations of open files. User buffers are user addresses. */
struct fileops {
    int (*read)(struct file *f, u32 ubuf, u32 n);
    int (*write)(struct file *f, u32 ubuf, u32 n);
    int (*ioctl)(struct file *f, u32 cmd, u32 arg);
    u32 (*poll)(struct file *f);                /* ready N2D_POLL* bits; NULL = always ready */
    int (*mmap)(struct file *f, u32 off, u32 len, u32 *phys);
    /* Shared mapping of ordinary pages (instead of mmap): the array of n pages at off, each with its own count. */
    int (*pages)(struct file *f, u32 off, u32 n, const u32 **pages);
    void (*release)(struct file *f);
    int seekable;
};

struct file {
    u32 ref;
    u32 flags;                  /* open flags */
    u32 pos;
    const struct fileops *ops;
    struct inode *inode;        /* NULL for pipes and sockets */
    void *priv;
};

/* Character/block devices, listed by devfs. */
struct device {
    const char *name;
    u32 mode;
    const struct fileops *ops;
    int (*open)(struct file *f);    /* optional; e.g. -ENODEV when absent */
    u32 (*size)(void);              /* optional; st_size */
};
int device_register(const struct device *d);        /* returns the rdev */
const struct device *device_get(u32 rdev);

/* mounts and inodes */
int vfs_mount(const char *path, struct super *sb);  /* "/" first */
void vfs_unmount_root(void);
struct inode *vfs_root(void);
struct inode *inode_ref(struct inode *ip);
void inode_put(struct inode *ip);
int inode_get(struct super *sb, u32 ino, struct inode **out);
void vfs_sync(void);

int path_lookup(struct inode *base, const char *path, struct inode **out);
int vfs_read(struct inode *ip, u32 off, void *buf, u32 n);  /* kernel buffer; loops */
int vfs_create_path(const char *path, u32 mode, struct inode **out); /* boot-time helper */
int vfs_open_console(struct proc *p);

/* files and descriptors */
struct file *file_alloc(const struct fileops *ops, u32 flags);
struct file *file_ref(struct file *f);
void file_close(struct file *f);
int fd_install(struct file *f, u32 cloexec, u32 from);  /* consumes f on error too */
struct file *fd_get(u32 fd);                            /* NULL = EBADF; borrowed reference */
void poll_notify(void);                                 /* some file may have become ready */
void fds_close_on_exec(void);

/* system calls (file part) */
int sys_openat_k(int dirfd, u32 upath, u32 flags, u32 mode);
int sys_close_k(u32 fd);
int sys_read_k(u32 fd, u32 ubuf, u32 n);
int sys_write_k(u32 fd, u32 ubuf, u32 n);
int sys_lseek_k(u32 fd, int off, u32 whence);
int sys_fstat_k(u32 fd, u32 ust);
int sys_fstatat_k(int dirfd, u32 upath, u32 ust, u32 flags);
int sys_getdents_k(u32 fd, u32 ubuf, u32 n);
int sys_mkdirat_k(int dirfd, u32 upath, u32 mode);
int sys_unlinkat_k(int dirfd, u32 upath, u32 flags);
int sys_renameat_k(int odirfd, u32 uold, int ndirfd, u32 unew);
int sys_ftruncate_k(u32 fd, int len);
int sys_chdir_k(u32 upath);
int sys_getcwd_k(u32 ubuf, u32 size);
int sys_dup_k(u32 fd);
int sys_dup3_k(u32 fd, u32 nfd, u32 flags);
int sys_fcntl_k(u32 fd, u32 cmd, u32 arg);
int sys_ioctl_k(u32 fd, u32 cmd, u32 arg);
int sys_pipe2_k(u32 ufds, u32 flags);
int sys_poll_k(u32 ufds, u32 nfds, int timeout);
int sys_fsync_k(u32 fd);
int sys_shm_create_k(u32 bytes);                        /* shm.c */
int sys_openpty_k(u32 ufds, u32 usize);                 /* pty.c */
int sys_linkat_k(int odirfd, u32 uold, int ndirfd, u32 unew, u32 flags);
int sys_fchmodat_k(int dirfd, u32 upath, u32 mode, u32 flags);
int sys_utimensat_k(int dirfd, u32 upath, u32 utimes, u32 flags);
int sys_statfs_k(u32 upath, u32 ubuf);

/* concrete file systems */
struct super *ramfs_create(void);
struct super *devfs_create(void);
void initrd_unpack(void);

#endif
