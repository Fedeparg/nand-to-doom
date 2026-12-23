/* DHCP client (RFC 2131, options from RFC 2132). */
#include "n2net_int.h"

#define BOOTP_LEN 236u
#define COOKIE 0x63825363u
#define LEASE_MAX_S 1728000u    /* renew at least this often: keeps deadlines within the clock's range */

#define FOREVER 0xffffffffu

enum { DISCOVER = 1, OFFER = 2, REQUEST = 3, ACK = 5, NAK = 6 };
enum { O_MASK = 1, O_ROUTER = 3, O_DNS = 6, O_REQ_IP = 50, O_LEASE = 51, O_TYPE = 53, O_SERVER = 54,
       O_PARAMS = 55, O_MAXSIZE = 57, O_T1 = 58, O_T2 = 59, O_CLIENT = 61 };

static uint8_t *opt32(uint8_t *o, uint32_t code, uint32_t v)
{
    o[0] = (uint8_t)code;
    o[1] = 4;
    put32(o + 2, v);
    return o + 6;
}

static void send_msg(struct n2net *n, uint32_t type)
{
    static const uint8_t params[] = { O_MASK, O_ROUTER, O_DNS, O_LEASE, O_T1, O_T2 };
    struct dhcp *d = &n->dhcp;
    int bound = d->state == DH_RENEWING || d->state == DH_REBINDING;
    uint32_t dst = d->state == DH_RENEWING ? d->server : BROADCAST;
    uint32_t src = bound ? n->ifc.ip : 0;
    uint8_t *m = n->txbuf + L4_OFF + UDP_HLEN, *o = m + BOOTP_LEN;

    if (type == REQUEST) d->asked = n->now;
    memset(m, 0, 300);
    m[0] = 1;
    m[1] = 1;
    m[2] = 6;
    put32(m + 4, d->xid);
    put16(m + 8, min32((n->now - d->started) / 1000, 65535));
    put32(m + 12, src);
    memcpy(m + 28, n->ifc.mac, 6);
    put32(o, COOKIE);
    o += 4;
    *o++ = O_TYPE;
    *o++ = 1;
    *o++ = (uint8_t)type;
    *o++ = O_CLIENT;
    *o++ = 7;
    *o++ = 1;
    memcpy(o, n->ifc.mac, 6);
    o += 6;
    if (d->state == DH_REQUESTING) {
        o = opt32(o, O_REQ_IP, d->offered);
        o = opt32(o, O_SERVER, d->server);
    }
    *o++ = O_MAXSIZE;
    *o++ = 2;
    put16(o, 1500);
    o += 2;
    *o++ = O_PARAMS;
    *o++ = (uint8_t)sizeof params;
    memcpy(o, params, sizeof params);
    o += sizeof params;
    *o++ = 255;
    n2n_udp_send(n, src, 68, dst, 67, m, max32((uint32_t)(o - m), 300));
}

/* 4, 8, 16 .. 64 seconds, give or take one */
static void retry_later(struct n2net *n)
{
    struct dhcp *d = &n->dhcp;
    uint32_t s = d->tries < 4 ? 4u << d->tries : 64;
    d->tries++;
    n2n_timer(n, &d->timer, s * 1000 - 1000 + n2n_random(n) % 2000);
}

static void discover(struct n2net *n)
{
    struct dhcp *d = &n->dhcp;
    if (d->state != DH_SELECTING) {
        d->state = DH_SELECTING;
        d->tries = 0;
        d->started = n->now;
    }
    d->xid = n2n_random(n);
    send_msg(n, DISCOVER);
    retry_later(n);
}

static void lose_address(struct n2net *n)
{
    n->ifc.ip = n->ifc.mask = n->ifc.gateway = n->ifc.dns = n->ifc.lease_s = 0;
    n->ifc.state = N2NET_DHCP_RUNNING;
    n2n_config_changed(n);
}

void n2net_dhcp_start(struct n2net *n)
{
    n2n_enter(n);
    memset(&n->dhcp, 0, sizeof n->dhcp);
    lose_address(n);
    discover(n);
    n2n_leave(n);
}

struct offer { uint32_t type, server, mask, router, dns, lease, t1, t2; };

static int parse(const uint8_t *p, uint32_t len, struct offer *f)
{
    memset(f, 0, sizeof *f);
    while (len && p[0] != 255) {
        uint32_t ol, v;
        if (p[0] == 0) {
            p++;
            len--;
            continue;
        }
        if (len < 2 || (ol = p[1]) > len - 2) return 0;
        v = ol >= 4 ? get32(p + 2) : 0;
        switch (p[0]) {
        case O_TYPE: f->type = ol ? p[2] : 0; break;
        case O_SERVER: f->server = v; break;
        case O_MASK: f->mask = v; break;
        case O_ROUTER: f->router = v; break;
        case O_DNS: f->dns = v; break;
        case O_LEASE: f->lease = v; break;
        case O_T1: f->t1 = v; break;
        case O_T2: f->t2 = v; break;
        }
        p += 2 + ol;
        len -= 2 + ol;
    }
    return f->type != 0;
}

static uint32_t default_mask(uint32_t ip)
{
    return ip < 0x80000000u ? 0xff000000u : ip < 0xc0000000u ? 0xffff0000u : 0xffffff00u;
}

static void bound(struct n2net *n, uint32_t ip, const struct offer *f)
{
    struct dhcp *d = &n->dhcp;
    int changed = n->ifc.ip != ip;

    if (f->server) d->server = f->server;
    d->state = DH_BOUND;
    d->lease_start = d->asked;
    d->lease_s = f->lease == 0 || (f->lease > LEASE_MAX_S && f->lease != FOREVER) ? LEASE_MAX_S : f->lease;
    d->t2_s = f->t2 && f->t2 < d->lease_s ? f->t2 : d->lease_s - d->lease_s / 8;
    d->t1_s = f->t1 && f->t1 < d->t2_s ? f->t1 : min32(d->lease_s / 2, d->t2_s);
    d->timer.on = d->lease_s != FOREVER;
    d->timer.at = d->lease_start + d->t1_s * 1000;
    n->ifc.ip = ip;
    n->ifc.mask = f->mask ? f->mask : default_mask(ip);
    n->ifc.gateway = f->router;
    n->ifc.dns = f->dns;
    n->ifc.lease_s = d->lease_s;
    n->ifc.state = N2NET_UP;
    if (changed) n2n_config_changed(n);
}

void n2n_dhcp_input(struct n2net *n, const uint8_t *p, uint32_t len)
{
    struct dhcp *d = &n->dhcp;
    struct offer f;
    uint32_t ip;

    if (len < BOOTP_LEN + 4 || p[0] != 2 || get32(p + 4) != d->xid || memcmp(p + 28, n->ifc.mac, 6) != 0 ||
        get32(p + BOOTP_LEN) != COOKIE || !parse(p + BOOTP_LEN + 4, len - BOOTP_LEN - 4, &f))
        return;
    ip = get32(p + 16);
    if (d->state == DH_SELECTING) {
        if (f.type != OFFER || !f.server || !ip || ip >= 0xe0000000u || (ip >> 24) == 127) return;
        d->state = DH_REQUESTING;
        d->tries = 0;
        d->offered = ip;
        d->server = f.server;
        send_msg(n, REQUEST);
        retry_later(n);
    } else if (d->state == DH_REQUESTING || d->state == DH_RENEWING || d->state == DH_REBINDING) {
        if (f.type == NAK) {
            if (n->ifc.ip) lose_address(n);
            d->state = DH_OFF;
            discover(n);
        } else if (f.type == ACK && ip == (d->state == DH_REQUESTING ? d->offered : n->ifc.ip)) {
            bound(n, ip, &f);
        }
    }
}

void n2n_dhcp_timers(struct n2net *n)
{
    struct dhcp *d = &n->dhcp;
    uint32_t age, until;

    if (!n2n_due(n, &d->timer)) return;
    d->timer.on = 0;
    switch (d->state) {
    case DH_SELECTING: discover(n); return;
    case DH_REQUESTING:
        if (d->tries >= 4) {
            d->state = DH_OFF;
            discover(n);
        } else {
            send_msg(n, REQUEST);
            retry_later(n);
        }
        return;
    default: break;
    }
    /* BOUND, RENEWING or REBINDING: ask the server, then anybody, then give up */
    age = (n->now - d->lease_start) / 1000;
    if (d->state == DH_BOUND) {
        d->xid = n2n_random(n);
        d->started = n->now;
    }
    if (age >= d->lease_s) {
        lose_address(n);
        d->state = DH_OFF;
        discover(n);
        return;
    }
    d->state = age >= d->t2_s ? DH_REBINDING : DH_RENEWING;
    until = d->state == DH_REBINDING ? d->lease_s : d->t2_s;
    send_msg(n, REQUEST);
    until -= age;
    n2n_timer(n, &d->timer, (until > 120 ? until / 2 : min32(until, 60)) * 1000);
}
