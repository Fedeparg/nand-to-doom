/* Physical memory: a buddy allocator with per-block reference counts, and a
 * size-class allocator (kmalloc) on top. RAM is identity mapped, so physical
 * and kernel virtual addresses are the same number.
 *
 * Page states: free block head (PG_FREE, order), allocated block head
 * (ref > 0, order), slab page (PG_SLAB, class), or tail of a block. */
#include "kernel.h"

#define PG_FREE 1
#define PG_SLAB 2
#define PG_ANON 4

struct page {
    struct page *next, *prev;   /* free list, or partial-slab list */
    void *objs;                 /* slab: free objects in this page */
    u32 ref;
    u16 inuse;                  /* slab: allocated objects */
    u8 order;
    u8 flags;                   /* slab class in the high nibble */
};

static struct page *pages;
static u32 first_pa, npages, nfree, ntotal, nanon;
static struct page freelist[PAGE_MAX_ORDER + 1];

#define NCLASS 8                /* 16 .. 2048 */
static struct page partial[NCLASS];

static u32 pg_pa(struct page *p) { return first_pa + ((u32)(p - pages) << PAGE_SHIFT); }

static struct page *pa_pg(u32 pa)
{
    u32 i = (pa - first_pa) >> PAGE_SHIFT;
    if (pa < first_pa || i >= npages) panic("page: bad address %p", pa);
    return &pages[i];
}

static void list_init(struct page *h) { h->next = h->prev = h; }

static void list_add(struct page *h, struct page *p)
{
    p->next = h->next;
    p->prev = h;
    h->next->prev = p;
    h->next = p;
}

static void list_del(struct page *p)
{
    p->prev->next = p->next;
    p->next->prev = p->prev;
    p->next = p->prev = NULL;
}

static void free_block(struct page *p, u32 order)
{
    u32 i = (u32)(p - pages);

    nfree += 1u << order;
    while (order < PAGE_MAX_ORDER) {
        u32 b = i ^ (1u << order);
        struct page *q = &pages[b];
        if (b + (1u << order) > npages || !(q->flags & PG_FREE) || q->order != order) break;
        list_del(q);
        q->flags = 0;
        i &= ~(1u << order);
        order++;
    }
    p = &pages[i];
    p->order = (u8)order;
    p->flags = PG_FREE;
    p->ref = 0;
    list_add(&freelist[order], p);
}

/* Manage [start, end); the page array is carved from the beginning. The first
 * page is aligned so that buddy numbering matches physical alignment. */
void page_init(u32 start, u32 end)
{
    u32 i, o, bytes, reserved;

    first_pa = N2D_RAM_BASE;
    npages = (end - first_pa) >> PAGE_SHIFT;
    pages = (struct page *)PG_UP(start);
    bytes = npages * (u32)sizeof(struct page);
    memset(pages, 0, bytes);
    reserved = (PG_UP((u32)pages + bytes) - first_pa) >> PAGE_SHIFT;
    for (o = 0; o <= PAGE_MAX_ORDER; o++) list_init(&freelist[o]);
    for (o = 0; o < NCLASS; o++) list_init(&partial[o]);
    for (i = 0; i < reserved; i++) pages[i].ref = 1;
    i = reserved;
    while (i < npages) {
        o = 0;
        while (o < PAGE_MAX_ORDER && !(i & ((2u << o) - 1)) && i + (2u << o) <= npages) o++;
        free_block(&pages[i], o);
        i += 1u << o;
    }
    ntotal = nfree;
}

void *page_alloc(int order)
{
    u32 o = (u32)order;
    struct page *p;

    while (o <= PAGE_MAX_ORDER && freelist[o].next == &freelist[o]) o++;
    if (o > PAGE_MAX_ORDER) return NULL;
    p = freelist[o].next;
    list_del(p);
    while (o > (u32)order) {
        struct page *b;
        o--;
        b = p + (1u << o);
        b->order = (u8)o;
        b->flags = PG_FREE;
        list_add(&freelist[o], b);
    }
    p->order = (u8)order;
    p->flags = 0;
    p->ref = 1;
    nfree -= 1u << order;
    return (void *)pg_pa(p);
}

void *page_zalloc(int order)
{
    void *p = page_alloc(order);
    if (p) memset(p, 0, PAGE_SIZE << order);
    return p;
}

void page_ref(u32 pa)
{
    struct page *p = pa_pg(pa);
    KASSERT(p->ref > 0);
    p->ref++;
}

void page_unref(u32 pa)
{
    struct page *p = pa_pg(pa);
    if ((pa & PAGE_MASK) || p->ref == 0 || (p->flags & (PG_FREE | PG_SLAB)))
        panic("page_unref(%p): ref %u flags %x", pa, p->ref, p->flags);
    if (--p->ref == 0) {
        if (p->flags & PG_ANON) nanon--;
        p->flags = 0;
        free_block(p, p->order);
    }
}

void page_free(void *p) { page_unref((u32)p); }
u32 page_refs(u32 pa) { return pa_pg(pa)->ref; }

void page_set_anon(u32 pa)
{
    struct page *p = pa_pg(pa);
    KASSERT(p->order == 0 && !(p->flags & PG_ANON));
    p->flags |= PG_ANON;
    nanon++;
}

u32 page_free_count(void) { return nfree; }
u32 page_total_count(void) { return ntotal; }
u32 page_anon_count(void) { return nanon; }

/* ---- kmalloc ---- */

void *kmalloc(u32 size)
{
    u32 c = 0, osz = 16, i;
    struct page *p;
    void **obj;

    while (osz < size && c < NCLASS) {
        osz <<= 1;
        c++;
    }
    if (c >= NCLASS) {
        int order = 0;
        if (size > (PAGE_SIZE << PAGE_MAX_ORDER)) return NULL;
        while ((PAGE_SIZE << order) < size) order++;
        return page_alloc(order);
    }
    p = partial[c].next;
    if (p == &partial[c]) {
        u32 base = (u32)page_alloc(0);
        if (!base) return NULL;
        p = pa_pg(base);
        p->flags = (u8)(PG_SLAB | (c << 4));
        p->inuse = 0;
        p->objs = NULL;
        for (i = PAGE_SIZE / osz; i-- > 0;) {
            obj = (void **)(base + i * osz);
            *obj = p->objs;
            p->objs = obj;
        }
        list_add(&partial[c], p);
    }
    obj = p->objs;
    p->objs = *obj;
    p->inuse++;
    if (!p->objs) list_del(p);
    return obj;
}

void *kzalloc(u32 size)
{
    void *p = kmalloc(size);
    if (p) memset(p, 0, size);
    return p;
}

void kfree(void *ptr)
{
    struct page *p;
    void **obj = ptr;
    u32 c;

    if (!ptr) return;
    p = pa_pg((u32)ptr);
    if (!(p->flags & PG_SLAB)) {
        page_unref((u32)ptr);
        return;
    }
    c = p->flags >> 4;
    if (((u32)ptr & ((16u << c) - 1)) || p->inuse == 0) panic("kfree(%p)", ptr);
    if (!p->objs) list_add(&partial[c], p);
    *obj = p->objs;
    p->objs = obj;
    if (--p->inuse == 0) {
        list_del(p);
        p->flags = 0;
        page_unref(PG_DOWN(ptr));
    }
}
