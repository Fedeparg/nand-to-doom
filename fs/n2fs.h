/* n2fs: a journaled Unix-style file system. Portable library, no globals.
 * On-disk format and guarantees: docs/contracts/FS.md.
 *
 * Every function returns 0 (or a count) on success and a negative N2D_E*
 * value on error. Names are (pointer, length) pairs, not NUL-terminated. */
#ifndef N2FS_H
#define N2FS_H

#include "n2fs_port.h"

#define N2FS_ROOT_INO 1u
#define N2FS_BLOCK_SIZE 4096u
#define N2FS_NAME_MAX 255u
#define N2FS_SYMLINK_MAX 4095u
#define N2FS_LINK_MAX 65535u
#define N2FS_MAX_SIZE 0xFFFFF000u  /* largest file, bytes */

struct n2fs;

struct n2fs_format_opts {          /* 0 = default for every field */
    uint32_t inodes;               /* rounded up to a multiple of 32 */
    uint32_t journal_blocks;
    uint64_t fs_id;
    int64_t time;                  /* creation time and root timestamps */
};

#define N2FS_MOUNT_RDONLY 1u       /* write nothing, not even journal replay */

struct n2fs_mount_opts {
    uint32_t flags;
    uint32_t cache_blocks;         /* buffer cache size; 0 = 256 (1 MiB); raised to the minimum needed */
};

struct n2fs_attr {
    uint32_t ino, mode, nlink, uid, gid, rdev;
    uint32_t blocks;               /* 4096-byte blocks; st_blocks = blocks * 8 */
    uint32_t generation;
    uint64_t size;                 /* always < 2^32 */
    int64_t atime, mtime, ctime;
};

#define N2FS_SET_MODE 1u           /* permission bits only; the type stays */
#define N2FS_SET_UID 2u
#define N2FS_SET_GID 4u
#define N2FS_SET_ATIME 8u
#define N2FS_SET_MTIME 16u

struct n2fs_dirent {
    uint32_t ino;
    uint8_t type;                  /* mode >> 12 */
    uint8_t namelen;
    char name[N2FS_NAME_MAX + 1];  /* NUL-terminated */
};

struct n2fs_statfs {
    uint32_t block_size;
    uint32_t total_blocks;         /* data area */
    uint32_t free_blocks;
    uint32_t total_inodes;
    uint32_t free_inodes;
    uint32_t name_max;
};

/* Volume. The port structure is copied. */
int n2fs_format(const struct n2fs_port *port, const struct n2fs_format_opts *opts);
int n2fs_mount(const struct n2fs_port *port, const struct n2fs_mount_opts *opts, struct n2fs **out);
/* Commits, checkpoints and frees the instance, also when it returns an error. */
int n2fs_unmount(struct n2fs *fs);
int n2fs_sync(struct n2fs *fs);
int n2fs_fsync(struct n2fs *fs, uint32_t ino);
int n2fs_statfs(struct n2fs *fs, struct n2fs_statfs *out);

/* Names */
int n2fs_lookup(struct n2fs *fs, uint32_t dir, const char *name, size_t len, uint32_t *ino);
/* Regular file, FIFO, socket or device node, according to the type bits of `mode` (0 = regular). */
int n2fs_create(struct n2fs *fs, uint32_t dir, const char *name, size_t len, uint32_t mode,
                uint32_t uid, uint32_t gid, uint32_t rdev, uint32_t *ino);
int n2fs_mkdir(struct n2fs *fs, uint32_t dir, const char *name, size_t len, uint32_t mode,
               uint32_t uid, uint32_t gid, uint32_t *ino);
int n2fs_symlink(struct n2fs *fs, uint32_t dir, const char *name, size_t len,
                 const char *target, size_t target_len, uint32_t uid, uint32_t gid, uint32_t *ino);
int n2fs_link(struct n2fs *fs, uint32_t ino, uint32_t dir, const char *name, size_t len);
int n2fs_unlink(struct n2fs *fs, uint32_t dir, const char *name, size_t len);
int n2fs_rmdir(struct n2fs *fs, uint32_t dir, const char *name, size_t len);
int n2fs_rename(struct n2fs *fs, uint32_t odir, const char *oname, size_t olen,
                uint32_t ndir, const char *nname, size_t nlen);
/* One entry per call. *cookie starts at 0 and is advanced. 1 = entry, 0 = end. */
int n2fs_readdir(struct n2fs *fs, uint32_t dir, uint32_t *cookie, struct n2fs_dirent *out);

/* Inodes. read/write/readlink return the byte count (count is capped at 2^30). */
int32_t n2fs_read(struct n2fs *fs, uint32_t ino, uint64_t off, void *buf, uint32_t count);
int32_t n2fs_write(struct n2fs *fs, uint32_t ino, uint64_t off, const void *buf, uint32_t count);
int n2fs_truncate(struct n2fs *fs, uint32_t ino, uint64_t size);
int32_t n2fs_readlink(struct n2fs *fs, uint32_t ino, char *buf, uint32_t size);
int n2fs_getattr(struct n2fs *fs, uint32_t ino, struct n2fs_attr *out);
int n2fs_setattr(struct n2fs *fs, uint32_t ino, const struct n2fs_attr *in, uint32_t mask);
/* Keep an inode alive after its last name goes (open files, cwd). Counted. */
int n2fs_hold(struct n2fs *fs, uint32_t ino);
int n2fs_release(struct n2fs *fs, uint32_t ino);

/* Consistency check. Mounts read-only (journal replayed in memory), writes nothing.
 * `report` (may be NULL) gets one NUL-terminated line per problem; `verbose` adds information lines.
 * Returns the number of problems (0 = clean), or -errno if the check could not run. */
struct n2fs_check_result {
    uint32_t files, dirs, symlinks, others;
    uint32_t used_blocks, free_blocks;
    uint32_t orphans;              /* unlinked inodes that the next mount will free */
    uint32_t journal_txns;         /* committed transactions waiting for replay */
    uint32_t journal_blocks;
};
int n2fs_check(const struct n2fs_port *port, int verbose,
               void (*report)(void *ctx, const char *line), void *report_ctx,
               struct n2fs_check_result *res);

/* Rewrite what can be restored with certainty: a damaged or differing copy of the
 * superblock, and the journal header. Not while mounted. Returns the number of
 * sectors written, or -errno. */
int n2fs_repair(const struct n2fs_port *port);

#endif
