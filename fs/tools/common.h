/* Shared by the n2fs tools: an n2fs port on top of a region of an image file.
 * Only stdio, stdlib and string, except hostdir.c (POSIX directories). */
#ifndef N2FS_TOOLS_COMMON_H
#define N2FS_TOOLS_COMMON_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../n2fs.h"
#include <n2d/abi.h>

struct image {
    FILE *f;
    unsigned long offset;          /* bytes */
    uint32_t sectors;
    int64_t time;                  /* what the file system sees as now */
    struct n2fs_port port;
};

extern const char *tool;           /* program name for messages */

/* Region options common to all tools. */
struct region {
    int has_offset, has_size;
    unsigned long offset, size;
};
void die(const char *what, const char *arg);
void die_err(const char *what, const char *arg, int err);
unsigned long parse_size(const char *s);          /* suffixes s (sectors), K, M, G */
/* Without options: the region in the N2DDISK1 header if there is one, else the whole file.
 * `create`: make the file, or make it longer, if needed. */
void image_open(struct image *im, const char *path, const struct region *rg, int writable, int create);
void image_close(struct image *im);
const char *err_name(int err);

/* hostdir.c */
struct host_info {
    int type;                      /* 'f', 'd', 'l' or '?' */
    uint32_t mode;
};
int host_stat(const char *path, struct host_info *hi);
char **host_list(const char *path, size_t *n);    /* sorted, without . and .. ; NULL on error */
int host_readlink(const char *path, char *buf, size_t size);
int host_mkdir(const char *path, uint32_t mode);  /* an existing directory is fine */
int host_symlink(const char *target, const char *path);
int host_chmod(const char *path, uint32_t mode);

/* copy.c */
void copy_in_file(struct n2fs *fs, const char *host, uint32_t dir, const char *name, uint32_t mode);
void copy_in_tree(struct n2fs *fs, const char *host, uint32_t dir);
char *join(const char *a, const char *b);

#endif
