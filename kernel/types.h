/* Basic types and helpers shared by every kernel source. No libc headers. */
#ifndef K_TYPES_H
#define K_TYPES_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef int s32;
typedef long long s64;

#ifndef NULL
#define NULL ((void *)0)
#endif

#define PAGE_SIZE 4096u
#define PAGE_SHIFT 12
#define PAGE_MASK (PAGE_SIZE - 1u)
#define PG_DOWN(x) ((u32)(x) & ~PAGE_MASK)
#define PG_UP(x) (((u32)(x) + PAGE_MASK) & ~PAGE_MASK)

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

static inline u32 min_u32(u32 a, u32 b) { return a < b ? a : b; }
static inline u32 max_u32(u32 a, u32 b) { return a > b ? a : b; }

static inline u32 mmio_r32(u32 va) { return *(volatile u32 *)va; }
static inline void mmio_w32(u32 va, u32 v) { *(volatile u32 *)va = v; }
static inline u8 mmio_r8(u32 va) { return *(volatile u8 *)va; }
static inline void mmio_w8(u32 va, u8 v) { *(volatile u8 *)va = v; }

#endif
