/* Address spaces. */
#ifndef K_VM_H
#define K_VM_H

#include "kernel.h"

/* Sv32 PTE bits */
#define PTE_V 0x001u
#define PTE_R 0x002u
#define PTE_W 0x004u
#define PTE_X 0x008u
#define PTE_U 0x010u
#define PTE_G 0x020u
#define PTE_A 0x040u
#define PTE_D 0x080u
#define PTE_COW 0x100u          /* software: write-protected only because it is shared */
#define PTE_LEAF (PTE_R | PTE_W | PTE_X)
#define PTE_PA(p) (((p) >> 10) << 12)
#define PA_PTE(pa) (((u32)(pa) >> 12) << 10)

/* Area flags */
#define AREA_SHARED 1           /* fork shares the pages writable; allocated eagerly */
#define AREA_DEVICE 2           /* maps physical addresses from .phys; not refcounted */
#define AREA_STACK 4            /* grows down on demand */

struct area {
    struct area *next;          /* sorted by address */
    u32 start, end;             /* page aligned */
    u16 prot;                   /* N2D_PROT_* */
    u16 flags;
    u32 phys;
};

struct vm {
    u32 *root;
    struct area *areas;
    u32 brk_start, brk_end;     /* heap; brk_end is byte-granular */
    u32 charged;                /* pages charged to the commit limit */
};

void vm_boot_init(void);                /* build the kernel map and turn paging on */
void vm_use_kernel(void);               /* leave any user address space */
void vm_use(struct vm *vm);
u32 kstack_alloc(u32 slot);             /* returns the stack top, or 0 */
void kstack_free(u32 slot);

struct vm *vm_create(void);
void vm_destroy(struct vm *vm);         /* must not be the active one */
struct vm *vm_fork(struct vm *src);     /* copy on write; src must be active */
int vm_map(struct vm *vm, u32 start, u32 len, u32 prot, u32 flags, u32 phys);
/* Shared mapping of n existing pages; takes a reference to each. */
int vm_map_pages(struct vm *vm, u32 start, const u32 *pages, u32 n, u32 prot);
int vm_unmap(struct vm *vm, u32 start, u32 len);
u32 vm_find_gap(struct vm *vm, u32 len); /* 0 if none */
int vm_range_free(struct vm *vm, u32 start, u32 end);
u32 vm_brk(struct vm *vm, u32 addr);    /* Linux semantics: returns the resulting break */
/* Make va accessible: demand-zero, copy on write, stack growth. access is a N2D_PROT_* bit.
 * 0, -EFAULT, or -ENOMEM. */
int vm_fault(struct vm *vm, u32 va, u32 access);
/* Kernel alias of a user byte, after faulting its page in; NULL if inaccessible.
 * Valid up to the end of the page while the owning process stays in the kernel. */
void *vm_pin(struct vm *vm, u32 va, int write);
/* Copy into an address space that need not be active, ignoring write protection (execve). */
int vm_poke(struct vm *vm, u32 va, const void *src, u32 n);
u32 vm_pages(struct vm *vm);            /* resident pages of the address space */
u32 vm_committed(void);

#endif
