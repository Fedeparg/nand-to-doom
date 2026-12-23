#include "sim.h"
#include <malloc.h>
#include <string.h>

int failures, checks;
const char *test_name = "";

uint32_t rnd(struct sim *s)
{
    uint64_t z = (s->rng += 0x9e3779b97f4a7c15u);       /* splitmix64 */
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return (uint32_t)((z ^ (z >> 31)) >> 16);
}

static int chance(struct sim *s, unsigned permille) { return permille && rnd(s) % 1000 < permille; }

static void enqueue(struct sim *s, struct frame *f)
{
    struct frame **pp = &s->q;
    f->serial = s->serial++;
    while (*pp && (int32_t)((*pp)->at - f->at) <= 0) pp = &(*pp)->next;
    f->next = *pp;
    *pp = f;
}

static uint64_t mix(uint64_t h, uint64_t v) { return (h ^ v) * 0x100000001b3u; }    /* FNV-1a, by the word */

static void trace(struct sim *s, int from, const uint8_t *f, uint32_t len)
{
    uint64_t h = mix(mix(mix(*s->trace, s->now), (uint64_t)from), len);
    uint32_t i;
    for (i = 0; i < len; i++) h = mix(h, f[i]);
    *s->trace = h;
}

/* The copies of one frame that leave the link at `start`. */
static void deliver_later(struct sim *s, int from, const uint8_t *data, uint32_t len, uint32_t start, int copies,
                          unsigned corrupt)
{
    const struct link_cfg *l = &s->link;
    while (copies--) {
        struct frame *f = calloc(1, sizeof *f);
        f->to = 1 - from;
        f->len = len;
        memcpy(f->data, data, len);
        f->at = start + l->delay_ms;
        if (chance(s, l->reorder)) f->at += 1 + rnd(s) % (l->jitter_ms + 1);
        /* ARP has no checksum (a real link has the FCS): only IP is damaged. One
         * flipped bit is always detectable by the Internet checksum. */
        if (len > 34 && data[13] == 0 && chance(s, corrupt)) {
            f->data[14 + rnd(s) % (len - 14)] ^= (uint8_t)(1u << rnd(s) % 8);
            s->corrupted++;
        }
        enqueue(s, f);
    }
}

static void router(struct sim *s, int from, const uint8_t *data, uint32_t len, uint32_t start)
{
    uint8_t whole[1520], f[1520];
    uint32_t off, c, max = (s->link.mtu - 20) / 8 * 8;

    memcpy(whole, data, len);
    if (chance(s, s->link.corrupt)) {
        whole[34 + rnd(s) % (len - 34)] ^= (uint8_t)(1u << rnd(s) % 8);
        s->corrupted++;
    }
    for (off = 0; off < len - 34; off += c) {
        c = min32(max, len - 34 - off);
        memcpy(f, whole, 34);
        memcpy(f + 34, whole + 34 + off, c);
        put16(f + 16, 20 + c);
        put16(f + 20, off / 8 | (off + c < len - 34 ? 0x2000u : 0));
        put16(f + 24, 0);
        put16(f + 24, n2n_fold(n2n_sum(0, f + 14, 20)));
        if (chance(s, s->link.piece_loss)) continue;
        deliver_later(s, from, f, 34 + c, start, 1 + chance(s, s->link.dup), 0);
    }
}

void sim_send(struct sim *s, int from, const void *data, uint32_t len)
{
    const struct link_cfg *l = &s->link;
    struct host *h = &s->h[from];
    int copies = 1 + chance(s, l->dup);
    uint32_t start = s->now;

    s->sent++;
    if (s->trace) trace(s, from, data, len);
    if (len < 14 || len > 1514) {
        CHECK(!"frame length");
        return;
    }
    if (l->kbps) {              /* serialise on a slow link with a bounded queue */
        if ((int32_t)(h->busy_until - s->now) > 0) start = h->busy_until;
        if (l->queue && start - s->now > l->queue * 12000 / l->kbps) {
            s->lost++;
            return;
        }
        h->busy_until = start + (len * 8 + l->kbps - 1) / l->kbps;
        start = h->busy_until;
    }
    if (chance(s, l->loss)) {
        s->lost++;
        return;
    }
    if (l->mtu && len > 14 + l->mtu && get16((const uint8_t *)data + 12) == ETYPE_IP) router(s, from, data, len, start);
    else deliver_later(s, from, data, len, start, copies, l->corrupt);
}

static void h_tx(void *ctx, const void *f, uint32_t len)
{
    struct host *h = ctx;
    sim_send(h->sim, h->id, f, len);
}
static uint32_t h_now(void *ctx) { return ((struct host *)ctx)->sim->now; }
static void *h_alloc(void *ctx, uint32_t size)
{
    struct host *h = ctx;
    void *p;
    if (chance(h->sim, h->alloc_fail)) return NULL;
    if (h->fail_at && --h->fail_at == 0) return NULL;
    h->allocs++;
    p = malloc(size);
    h->live += malloc_usable_size(p);           /* the size asked for, under ASan */
    if (h->live > h->peak) h->peak = h->live;
    return p;
}
static void h_free(void *ctx, void *p)
{
    struct host *h = ctx;
    h->allocs--;
    h->live -= malloc_usable_size(p);
    free(p);
}
static uint32_t h_random(void *ctx)
{
    struct sim *s = ((struct host *)ctx)->sim;
    return rnd(s) ^ rnd(s) << 11;
}
static void h_wakeup(void *ctx, struct n2net_sock *s)
{
    (void)s;
    ((struct host *)ctx)->wakeups++;
}

void sim_init(struct sim *s, uint64_t seed, const struct link_cfg *l)
{
    memset(s, 0, sizeof *s);
    s->rng = seed;
    s->now = 0xffffff00u;       /* the clock wraps soon after the start */
    if (l) s->link = *l;
    s->h[0].sim = s->h[1].sim = s;
    s->h[1].id = 1;
}

void sim_host(struct sim *s, int id, const struct n2net_config *c)
{
    struct n2net_port p;
    uint8_t mac[6] = { 2, 0, 0, 0, 0, 1 };
    mac[5] = (uint8_t)(id + 1);
    p.ctx = &s->h[id];
    p.tx = h_tx;
    p.now_ms = h_now;
    p.alloc = h_alloc;
    p.free = h_free;
    p.random = h_random;
    p.wakeup = h_wakeup;
    s->h[id].n = n2net_create(&p, mac, c);
}

void sim_two(struct sim *s, uint64_t seed, const struct link_cfg *l, const struct n2net_config *c)
{
    sim_init(s, seed, l);
    sim_host(s, 0, c);
    sim_host(s, 1, c);
    n2net_set_static(s->h[0].n, IP_A, 0xffffff00u, 0, 0);
    n2net_set_static(s->h[1].n, IP_B, 0xffffff00u, 0, 0);
}

void sim_free(struct sim *s)
{
    int i;
    while (s->q) {
        struct frame *f = s->q;
        s->q = f->next;
        free(f);
    }
    for (i = 0; i < 2; i++) {
        if (s->h[i].n) n2net_destroy(s->h[i].n);
        EQ(s->h[i].allocs, 0);
        EQ(s->h[i].live, 0);
    }
}

/* From a buffer of the exact size, so that ASan sees any read past the end. */
void sim_deliver(struct sim *s, int to, const void *data, uint32_t len)
{
    uint8_t *b = malloc(len ? len : 1);
    memcpy(b, data, len);
    n2net_input(s->h[to].n, b, len);
    free(b);
}

int sim_step(struct sim *s, uint32_t until)
{
    uint32_t best = until - s->now, t;
    int i, any = 0;

    if ((int32_t)best <= 0) return 0;
    if (s->q) {
        t = s->q->at - s->now;
        if ((int32_t)t < 0) t = 0;
        if (t < best) best = t, any = 1;
    }
    for (i = 0; i < 2; i++) {
        if (!s->h[i].n) continue;
        t = n2net_next_timeout(s->h[i].n);
        if (t < best) best = t, any = 1;
    }
    s->now += best;
    if (!any) return 0;
    while (s->q && (int32_t)(s->q->at - s->now) <= 0) {
        struct frame *f = s->q;
        s->q = f->next;
        if (s->h[f->to].n) sim_deliver(s, f->to, f->data, f->len);
        else if (s->tap) s->tap(s, f->data, f->len);
        free(f);
    }
    for (i = 0; i < 2; i++)
        if (s->h[i].n) n2net_poll(s->h[i].n, s->now);
    return 1;
}

void sim_run(struct sim *s, uint32_t ms)
{
    uint32_t until = s->now + ms;
    while (sim_step(s, until)) {}
}
