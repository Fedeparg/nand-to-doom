#ifndef _SYS_STATFS_H
#define _SYS_STATFS_H
#include <n2d/abi.h>
struct statfs {             /* same layout as struct n2d_statfs */
    unsigned int f_bsize;
    unsigned int f_blocks;
    unsigned int f_bfree;
    unsigned int f_files;
    unsigned int f_ffree;
    unsigned int f_namemax;
};
int statfs(const char *path, struct statfs *st);
#endif
