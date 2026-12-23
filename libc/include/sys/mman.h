#ifndef _SYS_MMAN_H
#define _SYS_MMAN_H
#include <n2d/abi.h>
#include <sys/types.h>
#define PROT_NONE 0
#define PROT_READ N2D_PROT_READ
#define PROT_WRITE N2D_PROT_WRITE
#define PROT_EXEC N2D_PROT_EXEC
#define MAP_SHARED N2D_MAP_SHARED
#define MAP_PRIVATE N2D_MAP_PRIVATE
#define MAP_FIXED N2D_MAP_FIXED
#define MAP_ANONYMOUS N2D_MAP_ANONYMOUS
#define MAP_ANON N2D_MAP_ANONYMOUS
#define MAP_FAILED ((void *)-1)
void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off);
int munmap(void *addr, size_t len);
/* Ours: a descriptor for zeroed memory to map with MAP_SHARED. */
int shm_create(size_t len);
#endif
