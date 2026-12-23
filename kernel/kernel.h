/* Core kernel services: assembly helpers, formatting, memory, time, interrupts. */
#ifndef K_KERNEL_H
#define K_KERNEL_H

#include <n2d/abi.h>
#include "layout.h"
#include "types.h"

/* csr.S, entry.S, switch.S */
u32 csr_sip(void);
void csr_set_sie(u32 v);
void csr_set_stvec(u32 v);
void csr_set_satp(u32 v);
void tlb_flush_page(u32 va);
void tlb_flush_all(void);
void icache_flush(void);
void cpu_wfi(void);
u64 time_now(void);
void csr_set_stimecmp(u64 when);
void context_switch(u32 *save_sp, u32 new_sp);
void call_on_stack(u32 stack_top, void (*fn)(void));

/* string.S, util.c */
void *memcpy(void *d, const void *s, u32 n);
void *memmove(void *d, const void *s, u32 n);
void *memset(void *d, int c, u32 n);
int memcmp(const void *a, const void *b, u32 n);
u32 str_len(const char *s);
int str_eq(const char *a, const char *b);
void str_copy(char *d, const char *s, u32 size); /* always terminates */
u64 div64_32(u64 n, u32 d, u32 *rem);

/* fmt.c, console output. Conversions: %d %u %x %p %s %c %% with width/0-padding, %ll{d,u,x} */
int fmt_format(char *buf, u32 size, const char *fmt, const u32 *args);
int ksnprintf(char *buf, u32 size, const char *fmt, ...);
void kprintf(const char *fmt, ...);
void kputs_raw(const char *s, u32 n);
void panic(const char *fmt, ...);
void machine_halt(u32 failcode); /* 0 = success; does not return */
void machine_reset(void);

#define KASSERT(e) do { if (!(e)) panic("assert %s:%d: %s", __FILE__, __LINE__, #e); } while (0)

/* Machine description, filled in at boot. */
struct machine {
    u32 n2d;          /* 1 on our machine, 0 on QEMU virt */
    u32 ram_size;
    u32 hz;           /* timebase */
    u32 features;     /* N2D_FEAT_* */
    u64 rtc_boot;     /* unix seconds at mtime 0 */
};
extern struct machine machine;

static inline u32 dev_va(u32 pa) { return pa + KDEV_OFFSET; }

/* page.c: buddy allocator over identity-mapped RAM. Order n = 2^n pages. */
#define PAGE_MAX_ORDER 11
void page_init(u32 start, u32 end);
void *page_alloc(int order);          /* NULL when out of memory; ref = 1 */
void *page_zalloc(int order);
void page_free(void *p);              /* same as page_unref */
void page_ref(u32 pa);
void page_unref(u32 pa);              /* frees the block at zero */
u32 page_refs(u32 pa);
void page_set_anon(u32 pa);           /* counted as "resident" for commit accounting */
u32 page_free_count(void);
u32 page_total_count(void);
u32 page_anon_count(void);
void *kmalloc(u32 size);              /* 8-byte aligned (16 for size >= 16) */
void *kzalloc(u32 size);
void kfree(void *p);

u32 vm_available(void);               /* vm.c: pages not in use and not promised to anybody */

/* time.c */
struct ktimer {
    struct ktimer *next;
    u64 when;
    void (*fn)(void *arg);
    void *arg;
    int active;
};
void time_init(void);
void timer_start(struct ktimer *t, u64 when); /* restarts if active */
void timer_stop(struct ktimer *t);
void timer_run_expired(void);
void timer_program(void);             /* arm stimecmp for the next event */
u64 ms_to_ticks(u32 ms);
int timespec_to_ticks(const struct n2d_timespec *ts, u64 *ticks);
void ticks_to_timespec(u64 ticks, struct n2d_timespec *ts);
s64 time_unix(void);

/* irq.c */
void irq_init(void);
void irq_register(u32 irq, void (*fn)(void)); /* also enables it */
void irq_poll(void);                  /* handle everything pending now */

/* User memory. Pointers are plain u32 user addresses. 0 or -EFAULT. */
int copy_from_user(void *dst, u32 usrc, u32 n);
int copy_to_user(u32 udst, const void *src, u32 n);
int zero_user(u32 udst, u32 n);
int user_range_ok(u32 ua, u32 n);
/* Length, or -EFAULT, or -ENAMETOOLONG if no NUL within size bytes. */
int copy_str_from_user(char *dst, u32 usrc, u32 size);

/* random.c */
void random_bytes(void *buf, u32 n);
void random_stir(u32 v);

#endif
