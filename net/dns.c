/* DNS stub resolver (RFC 1035): A records over UDP, from the server in ifc.dns. */
#include "n2net_int.h"

#define DNS_TRIES 4
#define DNS_FIRST_MS 1500u
#define HDR 12u

enum { TYPE_A = 1, TYPE_CNAME = 5 };

static uint8_t lower(uint8_t c) { return c >= 'A' && c <= 'Z' ? (uint8_t)(c + 32) : c; }

static int dotted(const char *s, uint32_t *ip)
{
    uint32_t v = 0, part, digits;
    int i;
    for (i = 0; i < 4; i++) {
        part = digits = 0;
        while (*s >= '0' && *s <= '9' && digits < 4) {
            part = part * 10 + (uint32_t)(*s++ - '0');
            digits++;
        }
        if (!digits || part > 255 || *s != (i < 3 ? '.' : 0)) return 0;
        v = v << 8 | part;
        s++;
    }
    *ip = v;
    return 1;
}

/* "a.bc" to 1 a 2 b c 0; returns the length, 0 if malformed */
static uint32_t encode(const char *s, uint8_t *out)
{
    uint32_t at = 0, len;
    while (*s) {
        for (len = 0; s[len] && s[len] != '.'; len++) {
            if (len == 63 || at + len + 2 > DNS_NAME_MAX) return 0;
            out[at + 1 + len] = lower((uint8_t)s[len]);
        }
        if (!len) return 0;
        out[at] = (uint8_t)len;
        at += len + 1;
        s += len;
        if (*s == '.') s++;
    }
    if (!at || at >= DNS_NAME_MAX) return 0;
    out[at] = 0;
    return at + 1;
}

/* Expand the name at p[at]; returns its length (0 = malformed) and where it ends. */
static uint32_t expand(const uint8_t *p, uint32_t len, uint32_t at, uint8_t *out, uint32_t *end)
{
    uint32_t n = 0, i, limit = at;
    int jumped = 0;

    for (;;) {
        uint32_t c;
        if (at >= len) return 0;
        c = p[at];
        if ((c & 0xc0) == 0xc0) {
            uint32_t to;
            if (at + 1 >= len) return 0;
            to = (c & 0x3f) << 8 | p[at + 1];
            if (!jumped) *end = at + 2;
            jumped = 1;
            if (to >= limit) return 0;          /* only backwards: no loops */
            at = limit = to;
            continue;
        }
        if ((c & 0xc0) || at + 1 + c > len || n + c + 1 > DNS_NAME_MAX) return 0;
        out[n++] = (uint8_t)c;
        for (i = 0; i < c; i++) out[n++] = lower(p[at + 1 + i]);
        at += c + 1;
        if (!c) {
            if (!jumped) *end = at;
            return n;
        }
    }
}

static void complete(struct n2net *n, struct dns_query *q, int result, uint32_t ip)
{
    q->done = 1;
    q->result = result;
    q->ip = ip;
    q->timer.on = 0;
    n2n_wake(n, NULL);
}

static void ask(struct n2net *n, struct dns_query *q)
{
    uint8_t *m = n->txbuf + L4_OFF + UDP_HLEN;

    n2n_timer(n, &q->timer, DNS_FIRST_MS << q->tries);
    q->tries++;
    q->id = (uint16_t)n2n_random(n);
    q->port = (uint16_t)(49152 + (n2n_random(n) & 16383));
    memset(m, 0, HDR);
    put16(m, q->id);
    put16(m + 2, 0x0100);       /* recursion desired */
    put16(m + 4, 1);
    memcpy(m + HDR, q->qname, q->qlen);
    put16(m + HDR + q->qlen, TYPE_A);
    put16(m + HDR + q->qlen + 2, 1);
    n2n_udp_send(n, n2n_route(n, n->ifc.dns), q->port, n->ifc.dns, 53, m, HDR + q->qlen + 4);
}

int n2net_dns_start(struct n2net *n, const char *name)
{
    static const uint8_t localhost[] = "\011localhost";
    struct dns_query *q;
    uint32_t ip = 0;
    int i;

    for (i = 0; i < DNS_SLOTS; i++)
        if (!n->dns[i].used) break;
    if (i == DNS_SLOTS) return N2NET_ENOBUFS;
    q = &n->dns[i];
    memset(q, 0, sizeof *q);
    if (dotted(name, &ip)) {
        q->used = 1;
        q->done = 1;
        q->ip = ip;
        return i;
    }
    q->qlen = encode(name, q->qname);
    if (!q->qlen) return N2NET_EINVAL;
    if (q->qlen == sizeof localhost && memcmp(q->qname, localhost, sizeof localhost) == 0) {
        q->used = 1;
        q->done = 1;
        q->ip = N2NET_LOOPBACK;
        return i;
    }
    if (!n->ifc.dns || !n2n_route(n, n->ifc.dns)) return N2NET_ENETUNREACH;
    q->used = 1;
    n2n_enter(n);
    ask(n, q);
    n2n_leave(n);
    return i;
}

void n2net_dns_cancel(struct n2net *n, int id)
{
    if (id >= 0 && id < DNS_SLOTS) memset(&n->dns[id], 0, sizeof n->dns[id]);
}

int n2net_dns_result(struct n2net *n, int id, uint32_t *ip)
{
    int r;
    if (id < 0 || id >= DNS_SLOTS || !n->dns[id].used) return N2NET_EINVAL;
    if (!n->dns[id].done) return N2NET_EAGAIN;
    r = n->dns[id].result;
    *ip = n->dns[id].ip;
    n2net_dns_cancel(n, id);
    return r;
}

static void answer(struct n2net *n, struct dns_query *q, const uint8_t *p, uint32_t len)
{
    uint8_t want[DNS_NAME_MAX + 1], name[DNS_NAME_MAX + 1];
    uint32_t want_len, at, nl, flags = get16(p + 2), count = get16(p + 6), i;
    int pass, progress = 1;

    if (!(flags & 0x8000) || (flags & 0x7800) || get16(p + 4) != 1) return;
    want_len = expand(p, len, HDR, want, &at);
    if (want_len != q->qlen || memcmp(want, q->qname, want_len) != 0) return;
    if (at + 4 > len || get16(p + at) != TYPE_A || get16(p + at + 2) != 1) return;
    if ((flags & 15) == 3) {
        complete(n, q, N2NET_ENOENT, 0);
        return;
    }
    if (flags & 15) {           /* the server cannot tell */
        complete(n, q, N2NET_ECONNREFUSED, 0);
        return;
    }
    at += 4;
    /* Follow CNAMEs; records may come in any order, so go around again after each. */
    for (pass = 0; pass < 8 && progress; pass++) {
        uint32_t pos = at;
        progress = 0;
        for (i = 0; i < count && !progress; i++) {
            uint32_t type, rdlen, end;
            nl = expand(p, len, pos, name, &pos);
            if (!nl || pos + 10 > len) break;
            type = get16(p + pos);
            rdlen = get16(p + pos + 8);
            if (get16(p + pos + 2) != 1) type = 0;
            pos += 10;
            if (pos + rdlen > len) break;
            if (nl == want_len && memcmp(name, want, nl) == 0) {
                if (type == TYPE_A && rdlen == 4) {
                    complete(n, q, 0, get32(p + pos));
                    return;
                }
                if (type == TYPE_CNAME) {
                    want_len = expand(p, len, pos, want, &end);
                    if (!want_len) break;
                    progress = 1;
                }
            }
            pos += rdlen;
        }
    }
    /* A truncated answer without the address does not say that there is none. */
    complete(n, q, flags & 0x0200 ? N2NET_ECONNREFUSED : N2NET_ENOENT, 0);
}

int n2n_dns_input(struct n2net *n, uint32_t src, uint32_t sport, uint32_t dport,
                  const uint8_t *p, uint32_t len)
{
    int i;
    if (sport != 53 || src != n->ifc.dns) return 0;
    for (i = 0; i < DNS_SLOTS; i++) {
        struct dns_query *q = &n->dns[i];
        if (!q->used || q->done || q->port != dport) continue;
        if (len >= HDR && get16(p) == q->id) answer(n, q, p, len);
        return 1;
    }
    return 0;
}

int n2n_dns_waits(const struct n2net *n, uint32_t src, uint32_t sport, uint32_t dport)
{
    int i;
    if (sport != 53 || src != n->ifc.dns) return 0;
    for (i = 0; i < DNS_SLOTS; i++)
        if (n->dns[i].used && !n->dns[i].done && n->dns[i].port == dport) return 1;
    return 0;
}

void n2n_dns_timers(struct n2net *n)
{
    int i;
    for (i = 0; i < DNS_SLOTS; i++) {
        struct dns_query *q = &n->dns[i];
        if (!n2n_due(n, &q->timer)) continue;
        q->timer.on = 0;
        if (q->tries >= DNS_TRIES || !n->ifc.dns) complete(n, q, N2NET_ETIMEDOUT, 0);
        else ask(n, q);
    }
}
