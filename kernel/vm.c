/* Sv32 address spaces: the kernel map, user areas, demand-zero pages, copy on
 * write and commit accounting. See kernel/docs/MEMORY.md. */
#include "vm.h"
#include "proc.h"

extern char __text_start[], _etext[], __data_start[], _end[];

#define L1(va) ((u32)(va) >> 22)
#define L0(va) (((u32)(va) >> 12) & 1023)
#define KLEAF (PTE_V | PTE_G | PTE_A)
#define KRW (KLEAF | PTE_R | PTE_W | PTE_D)
#define USER_L1 L1(USER_TOP)

static u32 *kroot;
static u32 *kstack_l0;
static u32 committed;           /* pages promised to private mappings */
#define COMMIT_RESERVE 128      /* pages kept back for the kernel itself */

/* ---- kernel map ---- */

static void map_ram_4k(u32 region)
{
    u32 text0 = PG_DOWN(__text_start), text1 = PG_UP(_etext), data0 = PG_DOWN(__data_start);
    u32 *l0 = page_zalloc(0), i;

    KASSERT(l0);
    for (i = 0; i < 1024; i++) {
        u32 pa = region + i * PAGE_SIZE, flags;
        if (pa >= text0 && pa < text1) flags = KLEAF | PTE_R | PTE_X;
        else if (pa >= text1 && pa < data0) flags = KLEAF | PTE_R;
        else flags = KRW;
        l0[i] = PA_PTE(pa) | flags;
    }
    kroot[L1(region)] = PA_PTE(l0) | PTE_V;
}

static void map_super(u32 va, u32 pa) { kroot[L1(va)] = PA_PTE(pa) | KRW; }

void vm_boot_init(void)
{
    u32 pa, ram_end = N2D_RAM_BASE + machine.ram_size;
    u32 image_end = PG_UP(_end);

    kroot = page_zalloc(0);
    kstack_l0 = page_zalloc(0);
    KASSERT(kroot && kstack_l0);
    for (pa = N2D_RAM_BASE; pa < ram_end; pa += 0x400000) {
        if (pa < image_end) map_ram_4k(pa);
        else map_super(pa, pa);
    }
    map_super(dev_va(0x00000000), 0x00000000);          /* test finisher */
    map_super(dev_va(N2D_PLIC_BASE), N2D_PLIC_BASE);    /* priorities, enables, contexts 0-1 */
    map_super(dev_va(0x10000000), 0x10000000);          /* UART and the N2D devices */
    if (machine.features & N2D_FEAT_FB) map_super(KFB_BASE, N2D_FBMEM_BASE);
    kroot[L1(KSTACK_BASE)] = PA_PTE(kstack_l0) | PTE_V;
    csr_set_satp(0x80000000u | ((u32)kroot >> 12));
}

void vm_use_kernel(void) { csr_set_satp(0x80000000u | ((u32)kroot >> 12)); }
void vm_use(struct vm *vm) { csr_set_satp(0x80000000u | ((u32)vm->root >> 12)); }

u32 kstack_alloc(u32 slot)
{
    u32 base = KSTACK_BASE + slot * KSTACK_SLOT + (KSTACK_SLOT - KSTACK_SIZE);
    u32 *pte = &kstack_l0[L0(base)];
    u32 i, n = KSTACK_SIZE / PAGE_SIZE;

    for (i = 0; i < n; i++) {
        void *p = page_alloc(0);
        if (!p) {
            while (i-- > 0) {
                page_free((void *)PTE_PA(pte[i]));
                pte[i] = 0;
            }
            tlb_flush_all();
            return 0;
        }
        pte[i] = PA_PTE(p) | KRW;
    }
    tlb_flush_all();
    return base + KSTACK_SIZE;
}

void kstack_free(u32 slot)
{
    u32 base = KSTACK_BASE + slot * KSTACK_SLOT + (KSTACK_SLOT - KSTACK_SIZE);
    u32 *pte = &kstack_l0[L0(base)];
    u32 i;

    for (i = 0; i < KSTACK_SIZE / PAGE_SIZE; i++) {
        page_free((void *)PTE_PA(pte[i]));
        pte[i] = 0;
    }
    tlb_flush_all();
}

/* ---- commit accounting ----
 * Every accessible private page of every address space is charged when it is
 * mapped, so a later demand-zero or copy-on-write fault finds memory. Read-only
 * pages count too: the first read of one takes a page like a write does. */

u32 vm_available(void)
{
    u32 used = page_anon_count();
    u32 promised = (committed > used ? committed - used : 0) + COMMIT_RESERVE;
    u32 nfree = page_free_count();
    return nfree > promised ? nfree - promised : 0;
}

u32 vm_committed(void) { return committed; }

static u32 *walk(struct vm *vm, u32 va, int create);

/* Promise the pages of [start, end), and get the page tables they will need. */
static int charge(struct vm *vm, u32 start, u32 end)
{
    u32 n = (end - start) >> PAGE_SHIFT, va;
    if (n > vm_available()) return -N2D_ENOMEM;
    for (va = start & ~0x3fffffu; va < end; va += 0x400000)
        if (!(vm->root[L1(va)] & PTE_V) && (!vm_available() || !walk(vm, va, 1))) return -N2D_ENOMEM;
    if (n > vm_available()) return -N2D_ENOMEM;
    committed += n;
    vm->charged += n;
    return 0;
}

static void uncharge(struct vm *vm, u32 n)
{
    KASSERT(vm->charged >= n && committed >= n);
    vm->charged -= n;
    committed -= n;
}

static int area_charged(const struct area *a)
{
    return a->prot && !(a->flags & (AREA_SHARED | AREA_DEVICE));
}

/* ---- page tables ---- */

static u32 *walk(struct vm *vm, u32 va, int create)
{
    u32 *e = &vm->root[L1(va)];
    if (!(*e & PTE_V)) {
        void *t;
        if (!create || !(t = page_zalloc(0))) return NULL;
        *e = PA_PTE(t) | PTE_V;
    }
    return (u32 *)PTE_PA(*e) + L0(va);
}

static u32 leaf_flags(u32 prot)
{
    u32 f = PTE_V | PTE_U | PTE_A | PTE_R;
    if (prot & N2D_PROT_WRITE) f |= PTE_W | PTE_D;
    if (prot & N2D_PROT_EXEC) f |= PTE_X;
    return f;
}

/* Drop the page behind a leaf PTE. */
static void drop_pte(u32 *pte, const struct area *a)
{
    if ((*pte & PTE_V) && !(a->flags & AREA_DEVICE)) page_unref(PTE_PA(*pte));
    *pte = 0;
}

static void drop_range(struct vm *vm, const struct area *a, u32 start, u32 end)
{
    u32 va = start;
    while (va < end) {
        u32 *pte = walk(vm, va, 0);
        if (!pte) {                             /* skip the whole 4 MiB */
            va = (va & ~0x3fffffu) + 0x400000;
            continue;
        }
        drop_pte(pte, a);
        va += PAGE_SIZE;
    }
}

/* ---- address spaces ---- */

struct vm *vm_create(void)
{
    struct vm *vm = kzalloc(sizeof *vm);
    if (!vm) return NULL;
    vm->root = page_zalloc(0);
    if (!vm->root) {
        kfree(vm);
        return NULL;
    }
    memcpy(vm->root + USER_L1, kroot + USER_L1, (1024 - USER_L1) * 4);
    return vm;
}

u32 vm_pages(struct vm *vm)
{
    struct area *a;
    u32 va, n = 0;
    for (a = vm->areas; a; a = a->next)
        for (va = a->start; va < a->end; va += PAGE_SIZE) {
            u32 *pte = walk(vm, va, 0);
            if (!pte) va = (va & ~0x3fffffu) + 0x400000 - PAGE_SIZE;    /* no table */
            else if (*pte & PTE_V) n++;
        }
    return n;
}

void vm_destroy(struct vm *vm)
{
    u32 i;
    while (vm->areas) {
        struct area *a = vm->areas;
        drop_range(vm, a, a->start, a->end);
        if (area_charged(a)) uncharge(vm, (a->end - a->start) >> PAGE_SHIFT);
        vm->areas = a->next;
        kfree(a);
    }
    KASSERT(vm->charged == 0);
    for (i = 0; i < USER_L1; i++)
        if (vm->root[i] & PTE_V) page_free((void *)PTE_PA(vm->root[i]));
    page_free(vm->root);
    kfree(vm);
}

struct vm *vm_fork(struct vm *src)
{
    struct vm *vm = vm_create();
    struct area *a, **tail;

    if (!vm) return NULL;
    vm->brk_start = src->brk_start;
    vm->brk_end = src->brk_end;
    tail = &vm->areas;
    for (a = src->areas; a; a = a->next) {
        struct area *n = kmalloc(sizeof *n);
        u32 va;
        if (!n) goto fail;
        *n = *a;
        n->next = NULL;
        if (area_charged(a) && charge(vm, a->start, a->end) < 0) {
            kfree(n);
            goto fail;
        }
        *tail = n;
        tail = &n->next;
        for (va = a->start; va < a->end; va += PAGE_SIZE) {
            u32 *from = walk(src, va, 0), *to;
            if (!from) {
                va = (va & ~0x3fffffu) + 0x400000 - PAGE_SIZE;
                continue;
            }
            if (!(*from & PTE_V)) continue;
            to = walk(vm, va, 1);
            if (!to) goto fail;
            if ((*from & PTE_W) && !(a->flags & (AREA_SHARED | AREA_DEVICE)))
                *from = (*from & ~(PTE_W | PTE_D)) | PTE_COW;
            if (!(a->flags & AREA_DEVICE)) page_ref(PTE_PA(*from));
            *to = *from;
        }
    }
    tlb_flush_all();
    return vm;
fail:
    tlb_flush_all();
    vm_destroy(vm);
    return NULL;
}

int vm_range_free(struct vm *vm, u32 start, u32 end)
{
    struct area *a;
    for (a = vm->areas; a && a->start < end; a = a->next)
        if (a->end > start) return 0;
    return 1;
}

/* Highest gap below USER_MMAP_TOP. */
u32 vm_find_gap(struct vm *vm, u32 len)
{
    u32 best = 0, prev_end = vm->brk_end ? PG_UP(vm->brk_end) : USER_BASE;
    struct area *a;

    len = PG_UP(len);
    for (a = vm->areas;; a = a->next) {
        u32 lim = a ? min_u32(a->start, USER_MMAP_TOP) : USER_MMAP_TOP;
        if (lim > prev_end && lim - prev_end >= len) best = lim - len;
        if (!a || a->start >= USER_MMAP_TOP) break;
        prev_end = max_u32(prev_end, a->end);
    }
    return best;
}

int vm_map(struct vm *vm, u32 start, u32 len, u32 prot, u32 flags, u32 phys)
{
    struct area *a, **pp = &vm->areas;
    u32 end = start + len, va;
    int r;

    KASSERT(!(start & PAGE_MASK) && !(len & PAGE_MASK));
    if (len == 0 || start < USER_BASE || end <= start || end > USER_TOP) return -N2D_EINVAL;
    if (!vm_range_free(vm, start, end)) return -N2D_EEXIST;
    a = vm_available() ? kzalloc(sizeof *a) : NULL;
    if (!a) return -N2D_ENOMEM;
    a->start = start;
    a->end = end;
    a->prot = (u16)prot;
    a->flags = (u16)flags;
    a->phys = phys;
    if (area_charged(a)) {
        r = charge(vm, start, end);
        if (r < 0) {
            kfree(a);
            return r;
        }
    } else if ((flags & AREA_SHARED) && !(flags & AREA_DEVICE) && (len >> PAGE_SHIFT) > vm_available()) {
        kfree(a);
        return -N2D_ENOMEM;
    }
    while (*pp && (*pp)->start < start) pp = &(*pp)->next;
    a->next = *pp;
    *pp = a;
    if (prot && (flags & (AREA_SHARED | AREA_DEVICE))) {
        for (va = start; va < end; va += PAGE_SIZE) {
            u32 *pte = walk(vm, va, 1);
            u32 pa = (flags & AREA_DEVICE) ? phys + (va - start) : pte ? (u32)page_zalloc(0) : 0;
            if (!pte || !pa) {
                vm_unmap(vm, start, len);
                return -N2D_ENOMEM;
            }
            *pte = PA_PTE(pa) | leaf_flags(prot);
        }
        tlb_flush_all();
    }
    return 0;
}

int vm_map_pages(struct vm *vm, u32 start, const u32 *pages, u32 n, u32 prot)
{
    /* An empty shared area first; vm_map would fill it with fresh pages. */
    struct area *a, **pp = &vm->areas;
    u32 end = start + n * PAGE_SIZE, i;

    KASSERT(!(start & PAGE_MASK) && n);
    if (start < USER_BASE || end <= start || end > USER_TOP) return -N2D_EINVAL;
    if (!vm_range_free(vm, start, end)) return -N2D_EEXIST;
    a = vm_available() ? kzalloc(sizeof *a) : NULL;
    if (!a) return -N2D_ENOMEM;
    a->start = start;
    a->end = end;
    a->prot = (u16)prot;
    a->flags = AREA_SHARED;
    while (*pp && (*pp)->start < start) pp = &(*pp)->next;
    a->next = *pp;
    *pp = a;
    for (i = 0; prot && i < n; i++) {
        u32 va = start + i * PAGE_SIZE;
        u32 *pte = walk(vm, va, 0);
        if (!pte && vm_available()) pte = walk(vm, va, 1);
        if (!pte) {
            vm_unmap(vm, start, n * PAGE_SIZE);
            return -N2D_ENOMEM;
        }
        page_ref(pages[i]);
        *pte = PA_PTE(pages[i]) | leaf_flags(prot);
    }
    tlb_flush_all();
    return 0;
}

int vm_unmap(struct vm *vm, u32 start, u32 len)
{
    u32 end = start + len;
    struct area **pp = &vm->areas, *a;

    /* A hole in the middle needs a second area: get it before changing anything.
     * What a charged area gives back pays for it; any other must find memory
     * that nobody was promised, as in vm_map. */
    struct area *spare = NULL;
    for (a = vm->areas; a; a = a->next) {
        if (a->start < start && a->end > end) {
            spare = area_charged(a) || vm_available() ? kmalloc(sizeof *spare) : NULL;
            if (!spare) return -N2D_ENOMEM;
        }
    }
    while ((a = *pp) != NULL && a->start < end) {
        u32 s = max_u32(a->start, start), e = min_u32(a->end, end);
        if (s >= e) {
            pp = &a->next;
            continue;
        }
        drop_range(vm, a, s, e);
        if (area_charged(a)) uncharge(vm, (e - s) >> PAGE_SHIFT);
        if (s == a->start && e == a->end) {
            *pp = a->next;
            kfree(a);
            continue;
        }
        if (s == a->start) {
            a->phys += e - s;
            a->start = e;
        } else if (e == a->end) {
            a->end = s;
        } else {
            *spare = *a;
            spare->start = e;
            spare->phys += e - a->start;
            a->end = s;
            a->next = spare;
        }
        pp = &a->next;
    }
    tlb_flush_all();
    return 0;
}

static struct area *find_area(struct vm *vm, u32 va)
{
    struct area *a;
    for (a = vm->areas; a && a->start <= va; a = a->next)
        if (va < a->end) return a;
    return NULL;
}

/* The heap is the area starting at brk_start, if any. */
u32 vm_brk(struct vm *vm, u32 addr)
{
    u32 old_end = PG_UP(vm->brk_end), new_end = PG_UP(addr);
    struct area *a;

    if (addr < vm->brk_start || addr >= USER_MMAP_TOP) return vm->brk_end;
    if (new_end > old_end) {
        if (!vm_range_free(vm, old_end, new_end)) return vm->brk_end;
        a = old_end > vm->brk_start ? find_area(vm, old_end - 1) : NULL;
        if (a && a->end == old_end && a->flags == 0 && a->prot == (N2D_PROT_READ | N2D_PROT_WRITE)) {
            if (charge(vm, old_end, new_end) < 0) return vm->brk_end;
            a->end = new_end;
        } else if (vm_map(vm, old_end, new_end - old_end, N2D_PROT_READ | N2D_PROT_WRITE, 0, 0) < 0) {
            return vm->brk_end;
        }
    } else if (new_end < old_end) {
        if (vm_unmap(vm, new_end, old_end - new_end) < 0) return vm->brk_end;
    }
    /* Bytes given back within the last page must read as zero if they return. */
    if (addr < vm->brk_end && (addr & PAGE_MASK)) {
        u32 *pte = walk(vm, addr, 0);
        if (pte && (*pte & PTE_V)) {
            u8 *p = vm_pin(vm, addr, 1);
            if (p) memset(p, 0, PAGE_SIZE - (addr & PAGE_MASK));
        }
    }
    vm->brk_end = addr;
    return addr;
}

int vm_fault(struct vm *vm, u32 va, u32 access)
{
    struct area *a = find_area(vm, va);
    u32 page = PG_DOWN(va), *pte, pa;

    if (!a) {
        /* Stack growth: the nearest area above must be the stack. */
        for (a = vm->areas; a && a->start <= va; a = a->next) {}
        if (!a || !(a->flags & AREA_STACK) || page < USER_STACK_TOP - USER_STACK_MAX) return -N2D_EFAULT;
        if (charge(vm, page, a->start) < 0) return -N2D_ENOMEM;
        a->start = page;
    }
    if (!(a->prot & access)) return -N2D_EFAULT;
    pte = walk(vm, page, 1);
    if (!pte) return -N2D_ENOMEM;
    if (!(*pte & PTE_V)) {
        pa = (u32)page_zalloc(0);
        if (!pa) return -N2D_ENOMEM;
        if (area_charged(a)) page_set_anon(pa);
        *pte = PA_PTE(pa) | leaf_flags(a->prot);
    } else if (access == N2D_PROT_WRITE && (*pte & PTE_COW)) {
        u32 old = PTE_PA(*pte);
        if (page_refs(old) > 1) {
            pa = (u32)page_alloc(0);
            if (!pa) return -N2D_ENOMEM;
            memcpy((void *)pa, (void *)old, PAGE_SIZE);
            page_set_anon(pa);
            page_unref(old);
        } else {
            pa = old;
        }
        *pte = PA_PTE(pa) | leaf_flags(a->prot);
    }
    /* else: already usable (a stale TLB entry); flushing is enough */
    tlb_flush_page(page);
    return 0;
}

static void *pa_alias(u32 pa)
{
    if (pa >= N2D_RAM_BASE) return (void *)pa;
    if (pa >= N2D_FBMEM_BASE && pa < N2D_FBMEM_BASE + N2D_FBMEM_SIZE) return (void *)(pa - N2D_FBMEM_BASE + KFB_BASE);
    return NULL;
}

void *vm_pin(struct vm *vm, u32 va, int write)
{
    u32 *pte, need = PTE_V | PTE_U | (write ? PTE_W : PTE_R);

    if (va < USER_BASE || va >= USER_TOP) return NULL;
    pte = walk(vm, va, 0);
    if (!pte || (*pte & need) != need) {
        if (vm_fault(vm, va, write ? N2D_PROT_WRITE : N2D_PROT_READ) < 0) return NULL;
        pte = walk(vm, va, 0);
    }
    return (char *)pa_alias(PTE_PA(*pte)) + (va & PAGE_MASK);
}

int vm_poke(struct vm *vm, u32 va, const void *src, u32 n)
{
    const char *s = src;
    while (n) {
        u32 chunk = min_u32(n, PAGE_SIZE - (va & PAGE_MASK));
        u32 *pte;
        struct area *a = find_area(vm, va);
        if (!a) return -N2D_EFAULT;
        pte = walk(vm, va, 0);
        if (!pte || !(*pte & PTE_V)) {
            int r = vm_fault(vm, va, a->prot & (0u - a->prot));
            if (r < 0) return r;
            pte = walk(vm, va, 0);
        }
        memcpy((void *)(PTE_PA(*pte) + (va & PAGE_MASK)), s, chunk);
        va += chunk;
        s += chunk;
        n -= chunk;
    }
    return 0;
}

/* ---- user memory access ---- */

int ucopy_raw(void *dst, const void *src, u32 n);
int uzero_raw(void *dst, u32 n);
int ustr_raw(char *dst, const char *src, u32 max);

int user_range_ok(u32 ua, u32 n)
{
    return ua < USER_TOP && n <= USER_TOP - ua;
}

int copy_from_user(void *dst, u32 usrc, u32 n)
{
    if (!user_range_ok(usrc, n)) return -N2D_EFAULT;
    return ucopy_raw(dst, (const void *)usrc, n);
}

int copy_to_user(u32 udst, const void *src, u32 n)
{
    if (!user_range_ok(udst, n)) return -N2D_EFAULT;
    return ucopy_raw((void *)udst, src, n);
}

int zero_user(u32 udst, u32 n)
{
    if (!user_range_ok(udst, n)) return -N2D_EFAULT;
    return uzero_raw((void *)udst, n);
}

int copy_str_from_user(char *dst, u32 usrc, u32 size)
{
    u32 max;
    int r;
    if (usrc >= USER_TOP) return -N2D_EFAULT;
    max = min_u32(size, USER_TOP - usrc);
    r = ustr_raw(dst, (const char *)usrc, max);
    if (r < 0) return r;
    if ((u32)r == max) return max < size ? -N2D_EFAULT : -N2D_ENAMETOOLONG;
    return r;
}
