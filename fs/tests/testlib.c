#include "testlib.h"

char die_context[256];

void on_die(void)
{
    if (die_context[0])
        fprintf(stderr, "  reproduce with: %s\n", die_context);
}

uint32_t rnd(struct rng *r)
{
    uint64_t z = (r->s += 0x9E3779B97F4A7C15u);
    z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9u;
    z = (z ^ z >> 27) * 0x94D049BB133111EBu;
    return (uint32_t)((z ^ z >> 31) >> 16);
}

uint32_t below(struct rng *r, uint32_t n)
{
    return n ? rnd(r) % n : 0;
}

static void push(struct wrec **v, size_t *n, size_t *cap, uint32_t sector, const uint8_t *data)
{
    if (*n == *cap) {
        *cap = *cap ? *cap * 2 : 1024;
        *v = realloc(*v, *cap * sizeof **v);
        CHECK(*v);
    }
    (*v)[*n].sector = sector;
    if (data)
        memcpy((*v)[*n].data, data, 512);
    ++*n;
}

static void range(struct ramdev *d, uint32_t sector, uint32_t count)
{
    if (count == 0 || sector >= d->sectors || count > d->sectors - sector)
        DIE("device access out of range: sector %u count %u of %u", sector, count, d->sectors);
}

static int fails(long *counter)
{
    return *counter && --*counter == 0;
}

static int ram_read(void *ctx, uint32_t sector, uint32_t count, void *buf)
{
    struct ramdev *d = ctx;
    range(d, sector, count);
    d->reads++;
    if (fails(&d->fail_read))
        return -N2D_EIO;
    memcpy(buf, d->mem + (size_t)sector * 512, (size_t)count * 512);
    return 0;
}

static int ram_write(void *ctx, uint32_t sector, uint32_t count, const void *buf)
{
    struct ramdev *d = ctx;
    const uint8_t *p = buf;
    uint32_t i;
    range(d, sector, count);
    d->writes++;
    if (fails(&d->fail_write))
        return -N2D_EIO;
    for (i = 0; i < count; i++) {
        if (d->recording)
            push(&d->log, &d->nlog, &d->caplog, sector + i, p + (size_t)i * 512);
        ram_poke(d, sector + i, p + (size_t)i * 512);
    }
    return 0;
}

static int ram_flush(void *ctx)
{
    struct ramdev *d = ctx;
    d->flushes++;
    if (fails(&d->fail_flush))
        return -N2D_EIO;
    if (d->recording)
        push(&d->log, &d->nlog, &d->caplog, FLUSH_MARK, 0);
    return 0;
}

static void *ram_alloc(void *ctx, size_t n)
{
    struct ramdev *d = ctx;
    d->allocs++;
    return malloc(n);
}

static void ram_dealloc(void *ctx, void *p)
{
    struct ramdev *d = ctx;
    CHECK(p);
    d->allocs--;
    free(p);
}

static int64_t ram_now(void *ctx)
{
    struct ramdev *d = ctx;
    return d->clock;
}

void ram_init(struct ramdev *d, uint32_t sectors)
{
    memset(d, 0, sizeof *d);
    d->sectors = sectors;
    d->mem = malloc((size_t)sectors * 512);
    CHECK(d->mem);
    memset(d->mem, 0xE5, (size_t)sectors * 512);
    d->clock = 1000;
}

void ram_free(struct ramdev *d)
{
    CHECK_EQ(d->allocs, 0);
    free(d->mem);
    free(d->log);
    free(d->undo);
    memset(d, 0, sizeof *d);
}

void ram_port(struct ramdev *d, struct n2fs_port *port)
{
    memset(port, 0, sizeof *port);
    port->ctx = d;
    port->sectors = d->sectors;
    port->read = ram_read;
    port->write = ram_write;
    port->flush = ram_flush;
    port->alloc = ram_alloc;
    port->free = ram_dealloc;
    port->now = ram_now;
}

void ram_poke(struct ramdev *d, uint32_t sector, const uint8_t *data)
{
    uint8_t *at = d->mem + (size_t)sector * 512;
    if (d->undoing)
        push(&d->undo, &d->nundo, &d->capundo, sector, at);
    memcpy(at, data, 512);
}

void ram_undo(struct ramdev *d, size_t mark)
{
    while (d->nundo > mark) {
        d->nundo--;
        memcpy(d->mem + (size_t)d->undo[d->nundo].sector * 512, d->undo[d->nundo].data, 512);
    }
}

static void print_line(void *ctx, const char *line)
{
    if (!*(int *)ctx)
        fprintf(stderr, "  fsck: %s\n", line);
}

int check_image(struct ramdev *d, int quiet, struct n2fs_check_result *res)
{
    struct n2fs_port port;
    ram_port(d, &port);
    port.write = 0;                /* the check must not need them */
    port.flush = 0;
    return n2fs_check(&port, 0, print_line, &quiet, res);
}
