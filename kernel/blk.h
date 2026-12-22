/* Sector disk, for file systems. Synchronous; never sleeps. 0 or negative error. */
#ifndef K_BLK_H
#define K_BLK_H
#include "kernel.h"
u32 blk_sectors(void);                          /* 0 = no disk */
int blk_read(u32 sector, void *buf);            /* 512 bytes, word aligned */
int blk_write(u32 sector, const void *buf);
int blk_flush(void);                            /* durability point */
#endif
