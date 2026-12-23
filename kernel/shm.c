/* Shared memory objects: a descriptor that owns zeroed pages, to be mapped with
 * MAP_SHARED by whoever holds it. Pages are single blocks with their own
 * reference count, so mappings outlive the descriptor. */
#include "proc.h"
#include "vfs.h"
#include "vm.h"

#define SHM_MAX_PAGES 4096u     /* 16 MiB */

struct shm {
    u32 n;
    u32 page[1];                /* n entries */
};

static void shm_free(struct shm *s)
{
    while (s->n) page_unref(s->page[--s->n]);
    kfree(s);
}

static void shm_release(struct file *f) { shm_free(f->priv); }

static int shm_pages(struct file *f, u32 off, u32 n, const u32 **pages)
{
    struct shm *s = f->priv;
    if (off >= s->n || n > s->n - off) return -N2D_EINVAL;
    *pages = s->page + off;
    return 0;
}

static const struct fileops shm_ops = { .pages = shm_pages, .release = shm_release };

int sys_shm_create_k(u32 bytes)
{
    u32 n = PG_UP(bytes) >> PAGE_SHIFT;
    struct shm *s;
    struct file *f;

    if (bytes == 0 || bytes > SHM_MAX_PAGES * PAGE_SIZE) return -N2D_EINVAL;
    if (n + 1 > vm_available()) return -N2D_ENOMEM;
    s = kmalloc((u32)sizeof *s + (n - 1) * 4);
    if (!s) return -N2D_ENOMEM;
    for (s->n = 0; s->n < n; s->n++) {
        if (s->n % 64 == 63) breathe();         /* others may have taken memory meanwhile */
        s->page[s->n] = vm_available() ? (u32)page_zalloc(0) : 0;
        if (!s->page[s->n]) {
            shm_free(s);
            return -N2D_ENOMEM;
        }
    }
    f = file_alloc(&shm_ops, N2D_O_RDWR);
    if (!f) {
        shm_free(s);
        return -N2D_ENFILE;
    }
    f->priv = s;
    return fd_install(f, 0, 0);
}
