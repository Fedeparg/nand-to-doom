/* TCP (RFC 9293), congestion control (RFC 5681, NewReno recovery RFC 6582,
 * Limited Transmit RFC 3042), retransmission timer (RFC 6298), RST/SYN checks (RFC 5961).
 *
 * Send side: the ring holds the bytes from snd_una on, sent or not; the FIN
 * follows the last one. snd_nxt goes back to snd_una after a timeout; snd_max
 * is the highest sequence number ever sent.
 * Receive side: the ring holds in-order data; out-of-order segments are written
 * at their final place behind it and described by the ranges in ooo[]. */
#include "n2net_int.h"

#define F_FIN 1u
#define F_SYN 2u
#define F_RST 4u
#define F_PSH 8u
#define F_ACK 16u

#define DEFAULT_MSS 536u
#define OUR_MSS (IP_MTU - IP_HLEN - TCP_HLEN)
#define RTO_INIT 1000u
#define RTO_AFTER_SYN_LOSS 3000u
#define CWND_MAX 1000000u

static int seq_lt(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }
static int seq_le(uint32_t a, uint32_t b) { return (int32_t)(a - b) <= 0; }

/* ---- ring buffers ---- */

static int ring_ready(struct n2net *n, struct ring *r, uint32_t cap)
{
    if (r->buf) return 1;
    r->buf = n->port.alloc(n->port.ctx, cap);
    r->cap = cap;
    r->start = r->len = 0;
    return r->buf != NULL;
}

static void ring_free(struct n2net *n, struct ring *r)
{
    n2n_free(n, r->buf);
    memset(r, 0, sizeof *r);
}

/* Offsets count from the first valid byte; writes may go beyond len. */
static void ring_put(struct ring *r, uint32_t off, const uint8_t *src, uint32_t len)
{
    uint32_t at = (r->start + off) % r->cap, first = min32(len, r->cap - at);
    memcpy(r->buf + at, src, first);
    memcpy(r->buf, src + first, len - first);
}

static void ring_get(const struct ring *r, uint32_t off, uint8_t *dst, uint32_t len)
{
    uint32_t at = (r->start + off) % r->cap, first = min32(len, r->cap - at);
    memcpy(dst, r->buf + at, first);
    memcpy(dst + first, r->buf, len - first);
}

static void ring_drop(struct ring *r, uint32_t len)
{
    if (!len) return;
    r->start = (r->start + len) % r->cap;
    r->len -= len;
}

/* ---- state changes ---- */

static void wake(struct n2net_sock *s)
{
    if (!s->orphan && !s->parent && !s->dead) n2n_wake(s->n, s);
}

static int synchronized(const struct n2net_sock *s) { return s->state >= T_ESTABLISHED; }

static void timers_off(struct n2net_sock *s) { s->rexmt.on = s->delack.on = s->life.on = 0; }

static void leave_parent(struct n2net_sock *s)
{
    struct n2net_sock *p = s->parent, **pp;
    if (!p) return;
    for (pp = &p->acceptq; *pp; pp = &(*pp)->acceptq_next) {
        if (*pp == s) {
            *pp = s->acceptq_next;
            break;
        }
    }
    p->nchildren--;
    s->parent = NULL;
}

/* The connection is over. err is what the application will hear, if it is there. */
static void finish(struct n2net_sock *s, int err)
{
    int unowned = s->orphan || s->parent;

    timers_off(s);
    s->state = T_CLOSED;
    ring_free(s->n, &s->snd);
    if (err) ring_free(s->n, &s->rcv);
    s->nooo = 0;
    if (unowned) {
        leave_parent(s);
        n2n_sock_free(s);
        return;
    }
    if (err) s->error = err;
    wake(s);
}

/* Whoever makes a server close first could fill the memory with these. */
#define TIME_WAIT_MAX 256u

static void limit_time_wait(struct n2net *n)
{
    struct n2net_sock *t, *oldest = NULL;
    uint32_t count = 0;

    for (t = n->socks; t; t = t->next) {
        if (t->dead || !t->orphan || t->state != T_TIME_WAIT) continue;
        count++;
        if (!oldest || seq_lt(t->life.at, oldest->life.at)) oldest = t;
    }
    if (count >= TIME_WAIT_MAX) finish(oldest, 0);
}

static void enter_time_wait(struct n2net_sock *s)
{
    limit_time_wait(s->n);
    s->state = T_TIME_WAIT;
    s->rexmt.on = 0;
    ring_free(s->n, &s->snd);
    n2n_timer(s->n, &s->life, 2 * s->n->cfg.tcp_msl_ms);
}

static void init_cwnd(struct n2net_sock *s)
{
    s->cwnd = s->mss > 2190 ? 2 * s->mss : s->mss > 1095 ? 3 * s->mss : 4 * s->mss;
    s->ssthresh = CWND_MAX;
}

static void established(struct n2net_sock *s)
{
    s->state = T_ESTABLISHED;
    init_cwnd(s);
    if (s->retries) {           /* the SYN was lost: be careful (RFC 5681 3.1, RFC 6298 5.7) */
        s->cwnd = s->mss;
        s->rto = max32(s->rto, RTO_AFTER_SYN_LOSS);
    }
    s->retries = s->backoff = 0;
    s->rexmt.on = 0;
    s->recover = s->iss;
    if (s->parent) {
        struct n2net_sock **pp = &s->parent->acceptq;
        while (*pp) pp = &(*pp)->acceptq_next;
        *pp = s;
        s->acceptq_next = NULL;
        n2n_wake(s->n, s->parent);
    } else {
        wake(s);
    }
}

/* ---- segment output ---- */

/* Header fields go to n->txbuf; len bytes of payload are already after them. */
static void emit(struct n2net *n, uint32_t src, uint32_t sport, uint32_t dst, uint32_t dport,
                 uint32_t seq, uint32_t ack, uint32_t flags, uint32_t wnd, uint32_t hlen, uint32_t len)
{
    uint8_t *p = n->txbuf + L4_OFF;

    put16(p, sport);
    put16(p + 2, dport);
    put32(p + 4, seq);
    put32(p + 8, ack);
    p[12] = (uint8_t)(hlen / 4 << 4);
    p[13] = (uint8_t)flags;
    put16(p + 14, wnd);
    put16(p + 16, 0);
    put16(p + 18, 0);
    put16(p + 16, n2n_fold(n2n_sum(n2n_pseudo(src, dst, PROTO_TCP, hlen + len), p, hlen + len)));
    n->st.tcp_tx++;
    if (flags & F_RST) n->st.tcp_rst_tx++;
    n2n_ip_output(n, src, dst, PROTO_TCP, hlen + len);
}

/* Window to advertise. The right edge never moves back, and moves forward only
 * in worthwhile steps (RFC 9293 3.8.6.2.2). */
static uint32_t window(struct n2net_sock *s)
{
    uint32_t cap = s->n->cfg.tcp_rcvbuf, edge = s->rcv_nxt + (cap - s->rcv.len);
    if (seq_lt(s->rcv_adv, s->rcv_nxt)) s->rcv_adv = s->rcv_nxt;
    if (seq_le(s->rcv_adv + min32(s->mss, cap / 2), edge)) s->rcv_adv = edge;
    return s->rcv_adv - s->rcv_nxt;
}

static void transmit(struct n2net_sock *s, uint32_t seq, uint32_t len, uint32_t flags)
{
    struct n2net *n = s->n;
    uint8_t *p = n->txbuf + L4_OFF;
    uint32_t hlen = TCP_HLEN, end = seq + len, wnd;

    if (flags & F_SYN) {
        p[20] = 2;
        p[21] = 4;
        put16(p + 22, OUR_MSS);
        hlen += 4;
    }
    if (len) ring_get(&s->snd, seq - s->snd_una, p + hlen, len);
    if (flags & (F_SYN | F_FIN)) end++;
    if (end != seq) {
        if (seq_lt(seq, s->snd_max)) {
            n->st.tcp_retransmits++;
            /* Karn: no RTT sample from anything retransmitted */
            if (s->timing && seq_lt(seq, s->rtt_seq)) s->timing = 0;
        } else if (!s->timing) {
            s->timing = 1;
            s->rtt_seq = end;
            s->rtt_start = n->now;
        }
        if (seq_lt(s->snd_max, end)) s->snd_max = end;
    }
    wnd = window(s);
    if (flags & F_ACK) {
        s->ack_now = s->ack_segs = 0;
        s->delack.on = 0;
    }
    emit(n, s->lip, s->lport, s->rip, s->rport, seq, flags & F_ACK ? s->rcv_nxt : 0, flags, wnd, hlen, len);
}

/* Sequence number for segments that carry nothing: past all we have sent, but
 * inside the peer's window, or it would not look at them. */
static uint32_t bare_seq(const struct n2net_sock *s)
{
    uint32_t edge = s->snd_una + s->snd_wnd;
    return seq_le(s->snd_max, edge) ? s->snd_max : edge;
}

static void send_ack(struct n2net_sock *s) { transmit(s, bare_seq(s), 0, F_ACK); }

static void send_rst(struct n2net_sock *s) { transmit(s, bare_seq(s), 0, F_RST | F_ACK); }

static void send_syn(struct n2net_sock *s)
{
    transmit(s, s->iss, 0, s->state == T_SYN_RCVD ? F_SYN | F_ACK : F_SYN);
    s->snd_nxt = s->iss + 1;
}

static void arm(struct n2net_sock *s)
{
    uint32_t t = s->rto, i;
    for (i = 0; i < s->backoff && t < s->n->cfg.tcp_rto_max_ms; i++) t *= 2;
    n2n_timer(s->n, &s->rexmt, min32(t, s->n->cfg.tcp_rto_max_ms));
}

static int can_transmit(const struct n2net_sock *s)
{
    return s->state == T_ESTABLISHED || s->state == T_CLOSE_WAIT || s->state == T_FIN_WAIT_1 ||
           s->state == T_CLOSING || s->state == T_LAST_ACK;
}

/* One segment from seq on, with at most max bytes. Returns the sequence space used. */
static uint32_t send_from(struct n2net_sock *s, uint32_t seq, uint32_t max)
{
    uint32_t off = seq - s->snd_una, len = min32(s->snd.len - off, max), flags = F_ACK;
    int last = off + len == s->snd.len;
    if (last && len) flags |= F_PSH;
    if (last && s->fin_queued == 1) flags |= F_FIN;
    transmit(s, seq, len, flags);
    return len + (flags & F_FIN);
}

/* Limited Transmit (RFC 3042): the first and the second duplicate ACK let one new
 * segment each go beyond cwnd. Their ACKs may be the third one that fast retransmit
 * needs, when the window is small. */
static uint32_t limited_transmit(const struct n2net_sock *s)
{
    return !s->in_recovery && s->dupacks < 3 && s->snd_nxt == s->snd_max ? s->dupacks * s->mss : 0;
}

static void output(struct n2net_sock *s)
{
    while (can_transmit(s)) {
        uint32_t off = s->snd_nxt - s->snd_una, wnd = min32(s->snd_wnd, s->cwnd + limited_transmit(s));
        uint32_t len, fin;
        if (off > s->snd.len) break;            /* the FIN is out too */
        len = min32(min32(s->snd.len - off, wnd > off ? wnd - off : 0), s->mss);
        fin = s->fin_queued == 1 && off + len == s->snd.len && s->snd_wnd > off + len;
        if (!fin) {
            if (!len) break;
            /* Sender's silly window avoidance and Nagle (RFC 9293 3.8.6.2.1) */
            if (len < s->mss && !seq_lt(s->snd_nxt, s->snd_max) && len < s->max_wnd / 2 &&
                !(off + len == s->snd.len && (off == 0 || s->nodelay)))
                break;
            if (s->fin_queued == 1 && off + len == s->snd.len) {
                /* room for the data but not for the FIN */
                transmit(s, s->snd_nxt, len, F_ACK | F_PSH);
                s->snd_nxt += len;
                break;
            }
        }
        s->snd_nxt += send_from(s, s->snd_nxt, len);
    }
    if (can_transmit(s) && !s->rexmt.on &&
        (s->snd_max != s->snd_una || s->snd.len || s->fin_queued == 1))
        arm(s);         /* waiting for an ACK, or for the window to open */
    if (s->ack_now && synchronized(s)) send_ack(s);
}

/* ---- timers ---- */

static void rexmt_timeout(struct n2net_sock *s)
{
    struct n2net *n = s->n;

    s->rexmt.on = 0;
    if (s->state == T_SYN_SENT || s->state == T_SYN_RCVD) {
        if (++s->retries > n->cfg.tcp_syn_retries) {
            finish(s, N2NET_ETIMEDOUT);
            return;
        }
        s->backoff++;
        n->st.tcp_timeouts++;
        send_syn(s);
        arm(s);
        return;
    }
    if (!can_transmit(s)) return;
    if (++s->retries > n->cfg.tcp_retries) {
        send_rst(s);
        finish(s, N2NET_ETIMEDOUT);
        return;
    }
    if (s->snd_wnd == 0 || s->snd_max == s->snd_una) {
        /* Persist: a probe beyond the closed window, or what fits in a tiny one */
        n->st.tcp_probes++;
        s->snd_nxt = s->snd_una;
        if (s->snd.len) transmit(s, s->snd_una, min32(s->snd.len, max32(1, min32(s->snd_wnd, s->mss))), F_ACK | F_PSH);
        else send_from(s, s->snd_una, 0);
    } else {
        n->st.tcp_timeouts++;
        if (s->retries == 1) s->ssthresh = max32((s->snd_max - s->snd_una) / 2, 2 * s->mss);
        s->cwnd = s->mss;
        s->snd_nxt = s->snd_una;
        s->recover = s->snd_max;
        s->in_recovery = s->dupacks = 0;
        s->timing = 0;
        s->snd_nxt += send_from(s, s->snd_una, min32(s->mss, s->snd_wnd));
    }
    if (s->backoff < 16) s->backoff++;
    arm(s);
}

void n2n_tcp_timers(struct n2net_sock *s)
{
    if (n2n_due(s->n, &s->life)) {
        finish(s, 0);
        return;
    }
    if (n2n_due(s->n, &s->delack)) {
        s->delack.on = 0;
        send_ack(s);
    }
    if (n2n_due(s->n, &s->rexmt)) rexmt_timeout(s);
}

static void rtt_sample(struct n2net_sock *s, uint32_t ack)
{
    int32_t r, d, rto;

    if (!s->timing || seq_lt(ack, s->rtt_seq)) return;
    s->timing = 0;
    r = tdiff(s->n->now, s->rtt_start);
    if (r < 0) return;
    if (r > 120000) r = 120000;
    if (s->srtt == 0) {
        s->srtt = r * 8;
        s->rttvar = r * 2;              /* R/2, scaled by 4 */
    } else {
        d = r - s->srtt / 8;
        s->srtt += d;                   /* 7/8 srtt + 1/8 r */
        if (d < 0) d = -d;
        s->rttvar += d - s->rttvar / 4; /* 3/4 rttvar + 1/4 |d| */
    }
    if (s->srtt < 1) s->srtt = 1;
    rto = s->srtt / 8 + (s->rttvar > 1 ? s->rttvar : 1);
    s->rto = min32(max32((uint32_t)rto, s->n->cfg.tcp_rto_min_ms), s->n->cfg.tcp_rto_max_ms);
}

/* ---- input ---- */

struct seg {
    uint32_t src, dst, sport, dport;
    uint32_t seq, ack, flags, wnd, mss;
    const uint8_t *data;
    uint32_t len;
};

static int parse(const uint8_t *p, uint32_t len, struct seg *g)
{
    uint32_t hl, i;

    if (len < TCP_HLEN) return 0;
    hl = (uint32_t)(p[12] >> 4) * 4;
    if (hl < TCP_HLEN || hl > len) return 0;
    g->sport = get16(p);
    g->dport = get16(p + 2);
    if (!g->sport || !g->dport) return 0;
    g->seq = get32(p + 4);
    g->ack = get32(p + 8);
    g->flags = p[13] & 31u;
    g->wnd = get16(p + 14);
    g->data = p + hl;
    g->len = len - hl;
    g->mss = DEFAULT_MSS;
    for (i = TCP_HLEN; i < hl && p[i] != 0;) {
        uint32_t ol;
        if (p[i] == 1) {
            i++;
            continue;
        }
        if (i + 1 >= hl || (ol = p[i + 1]) < 2 || i + ol > hl) break;
        if (p[i] == 2 && ol == 4) g->mss = get16(p + i + 2);
        i += ol;
    }
    return 1;
}

/* Reply to a segment that belongs to no connection. */
static void refuse(struct n2net *n, const struct seg *g)
{
    uint32_t len = g->len + ((g->flags & F_SYN) != 0) + ((g->flags & F_FIN) != 0);
    if (g->flags & F_RST) return;
    if (g->flags & F_ACK) emit(n, g->dst, g->dport, g->src, g->sport, g->ack, 0, F_RST, 0, TCP_HLEN, 0);
    else emit(n, g->dst, g->dport, g->src, g->sport, 0, g->seq + len, F_RST | F_ACK, 0, TCP_HLEN, 0);
}

static struct n2net_sock *find_conn(struct n2net *n, uint32_t lip, uint32_t lport, uint32_t rip, uint32_t rport)
{
    struct n2net_sock *s;
    for (s = n->socks; s; s = s->next)
        if (s->type == N2NET_STREAM && !s->dead && s->state >= T_SYN_SENT && s->lport == lport &&
            s->rport == rport && s->lip == lip && s->rip == rip)
            return s;
    return NULL;
}

static struct n2net_sock *find_listener(struct n2net *n, uint32_t ip, uint32_t port)
{
    struct n2net_sock *s, *any = NULL;
    for (s = n->socks; s; s = s->next) {
        if (s->type != N2NET_STREAM || s->dead || s->state != T_LISTEN || s->lport != port) continue;
        if (s->lip == ip) return s;
        if (s->lip == 0) any = s;
    }
    return any;
}

static void set_peer(struct n2net_sock *s, const struct seg *g)
{
    s->irs = g->seq;
    s->rcv_nxt = s->rcv_adv = g->seq + 1;
    s->mss = min32(max32(g->mss, 64), OUR_MSS);
    s->snd_wnd = s->max_wnd = g->wnd;
    s->snd_wl1 = g->seq;
    s->snd_wl2 = g->ack;
}

/* Makes room in a full queue: gives up the half-open connection that has waited
 * longest, if it has not answered the first SYN-ACK in time. */
static int drop_half_open(struct n2net_sock *l)
{
    struct n2net_sock *c, *worst = NULL;
    for (c = l->n->socks; c; c = c->next)
        if (!c->dead && c->parent == l && c->state == T_SYN_RCVD && c->retries &&
            (!worst || c->retries >= worst->retries))
            worst = c;
    if (!worst) return 0;
    finish(worst, 0);
    return 1;
}

static void listen_input(struct n2net_sock *l, const struct seg *g, uint32_t iss)
{
    struct n2net *n = l->n;
    struct n2net_sock *s;

    if (g->flags & F_RST) return;
    if (g->flags & F_ACK) {
        refuse(n, g);
        return;
    }
    if (!(g->flags & F_SYN)) return;
    /* A full queue ignores the SYN; the client will repeat it. */
    if (!n2n_route(n, g->src)) return;
    if (l->nchildren >= l->backlog && !drop_half_open(l)) return;
    s = n2n_sock_new(n, N2NET_STREAM);
    if (!s) return;
    s->parent = l;
    l->nchildren++;
    s->bound = 1;
    s->nodelay = l->nodelay;
    s->lip = g->dst;
    s->lport = (uint16_t)g->dport;
    s->rip = g->src;
    s->rport = (uint16_t)g->sport;
    s->iss = s->snd_una = s->snd_nxt = s->snd_max = iss;
    s->rto = max32(RTO_INIT, n->cfg.tcp_rto_min_ms);
    set_peer(s, g);
    s->state = T_SYN_RCVD;
    send_syn(s);
    arm(s);
}

static void syn_sent_input(struct n2net_sock *s, const struct seg *g)
{
    if (g->flags & F_ACK) {
        if (seq_le(g->ack, s->iss) || seq_lt(s->snd_max, g->ack)) {
            refuse(s->n, g);
            return;
        }
    }
    if (g->flags & F_RST) {
        if (g->flags & F_ACK) finish(s, N2NET_ECONNREFUSED);
        return;
    }
    if (!(g->flags & F_SYN)) return;
    set_peer(s, g);
    if (g->flags & F_ACK) {
        rtt_sample(s, g->ack);
        s->snd_una = g->ack;
        established(s);
        s->ack_now = 1;         /* data or FIN with the SYN, if any, will be repeated */
        output(s);
    } else {                    /* simultaneous open */
        s->state = T_SYN_RCVD;
        send_syn(s);
    }
}

static void resend_first(struct n2net_sock *s)
{
    if (s->snd.len || s->fin_queued == 1)
        send_from(s, s->snd_una, min32(s->mss, max32(1, s->snd_wnd)));
}

static int answer_empty(struct n2net_sock *s);

/* Returns 0 if the segment must be ignored from here on. */
static int ack_input(struct n2net_sock *s, const struct seg *g, int bare, int empty)
{
    uint32_t acked, data;
    int same_wnd = g->wnd == s->snd_wnd;

    if (seq_lt(s->snd_max, g->ack)) {
        if (!empty || answer_empty(s)) s->ack_now = 1;
        return 0;
    }
    if (seq_lt(g->ack, s->snd_una)) return 1;
    if (seq_lt(s->snd_wl1, g->seq) || (s->snd_wl1 == g->seq && seq_le(s->snd_wl2, g->ack))) {
        if (s->snd_wnd == 0 && g->wnd != 0) {   /* open again: leave persist mode */
            s->backoff = s->retries = 0;
            s->rexmt.on = 0;
        }
        s->snd_wnd = g->wnd;
        s->snd_wl1 = g->seq;
        s->snd_wl2 = g->ack;
        s->max_wnd = max32(s->max_wnd, g->wnd);
    }
    /* The peer is alive; an orphan does not wait forever for a window, though. */
    if (s->snd_wnd == 0 && !s->orphan) s->retries = 0;

    if (g->ack == s->snd_una) {
        if (!bare || !same_wnd || s->snd_max == s->snd_una || s->snd_wnd == 0) return 1;
        if (s->dupacks == 0) s->lt_from = s->snd_max;
        if (s->dupacks < 255) s->dupacks++;
        if (s->in_recovery) {
            s->cwnd = min32(s->cwnd + s->mss, CWND_MAX);
        } else if (s->dupacks == 3 && seq_lt(s->recover, g->ack)) {
            s->n->st.tcp_fast_retransmits++;
            s->ssthresh = max32((s->lt_from - s->snd_una) / 2, 2 * s->mss);     /* without the extra ones */
            s->recover = s->snd_max;
            s->in_recovery = 1;
            resend_first(s);
            s->cwnd = s->ssthresh + 3 * s->mss;
            arm(s);
        }
        return 1;
    }

    acked = g->ack - s->snd_una;
    rtt_sample(s, g->ack);
    data = min32(acked, s->snd.len);
    ring_drop(&s->snd, data);
    if (acked > data) s->fin_queued = 2;        /* our FIN is acknowledged */
    s->snd_una = g->ack;
    if (seq_lt(s->snd_nxt, s->snd_una)) s->snd_nxt = s->snd_una;
    s->dupacks = s->retries = s->backoff = 0;
    s->rexmt.on = 0;
    if (s->snd_una != s->snd_max) arm(s);
    if (s->in_recovery) {
        if (seq_le(s->recover, g->ack)) {
            s->in_recovery = 0;
            s->cwnd = min32(s->ssthresh, max32(s->snd_max - s->snd_una, s->mss) + s->mss);
        } else {                /* partial: the next hole */
            resend_first(s);
            s->cwnd = s->cwnd > acked ? s->cwnd - acked : 0;
            s->cwnd = max32(s->cwnd + (acked >= s->mss ? s->mss : 0), s->mss);
        }
    } else if (s->cwnd < s->ssthresh) {
        s->cwnd += min32(acked, s->mss);
    } else {
        s->cwnd = min32(s->cwnd + max32(s->mss * s->mss / s->cwnd, 1), CWND_MAX);
    }
    if (data) wake(s);
    return 1;
}

/* Remember [from, to) as received ahead of time; 0 = no room for one more range. */
static int ooo_add(struct n2net_sock *s, uint32_t from, uint32_t to)
{
    uint32_t i = 0, j, k;

    while (i < s->nooo && seq_lt(s->ooo[i].to, from)) i++;
    for (j = i; j < s->nooo && seq_le(s->ooo[j].from, to); j++) {
        if (seq_lt(s->ooo[j].from, from)) from = s->ooo[j].from;
        if (seq_lt(to, s->ooo[j].to)) to = s->ooo[j].to;
    }
    if (j == i) {               /* touches none: insert */
        if (s->nooo == OOO_MAX) return 0;
        for (k = s->nooo; k > i; k--) s->ooo[k] = s->ooo[k - 1];
        s->nooo++;
    } else {                    /* i..j-1 become one */
        for (k = j; k < s->nooo; k++) s->ooo[k - (j - i - 1)] = s->ooo[k];
        s->nooo -= j - i - 1;
    }
    s->ooo[i].from = from;
    s->ooo[i].to = to;
    return 1;
}

static void data_input(struct n2net_sock *s, uint32_t seq, const uint8_t *data, uint32_t len)
{
    uint32_t i;

    if (!ring_ready(s->n, &s->rcv, s->n->cfg.tcp_rcvbuf)) return;       /* as if lost */
    if (seq != s->rcv_nxt) {
        s->n->st.tcp_ooo++;
        s->ack_now = 1;         /* a duplicate ACK tells the sender about the hole */
        if (ooo_add(s, seq, seq + len)) ring_put(&s->rcv, s->rcv.len + (seq - s->rcv_nxt), data, len);
        return;
    }
    ring_put(&s->rcv, s->rcv.len, data, len);
    s->rcv.len += len;
    s->rcv_nxt += len;
    if (s->nooo) {
        s->ack_now = 1;
        while (s->nooo && seq_le(s->ooo[0].from, s->rcv_nxt)) {
            if (seq_lt(s->rcv_nxt, s->ooo[0].to)) {
                s->rcv.len += s->ooo[0].to - s->rcv_nxt;
                s->rcv_nxt = s->ooo[0].to;
            }
            s->nooo--;
            for (i = 0; i < s->nooo; i++) s->ooo[i] = s->ooo[i + 1];
        }
    }
    if (s->rd_shut) ring_drop(&s->rcv, s->rcv.len);
    if (++s->ack_segs >= 2 || s->n->cfg.tcp_delack_ms == 0) s->ack_now = 1;
    else if (!s->delack.on) n2n_timer(s->n, &s->delack, s->n->cfg.tcp_delack_ms);
    wake(s);
}

static void fin_input(struct n2net_sock *s)
{
    s->rcv_nxt++;
    s->fin_seen = 0;
    s->nooo = 0;                /* there is nothing after a FIN */
    s->ack_now = 1;
    if (s->state == T_ESTABLISHED) s->state = T_CLOSE_WAIT;
    else if (s->state == T_FIN_WAIT_1) s->state = T_CLOSING;
    else enter_time_wait(s);
    wake(s);
}

/* May an unacceptable segment that carries nothing be answered? Four times a
 * second at most: if both ends found each other's ACKs unacceptable, they would
 * go on for ever (RFC 5961 7). */
static int answer_empty(struct n2net_sock *s)
{
    if (s->empty_n && tdiff(s->n->now, s->empty_at) < 1000) return s->empty_n++ < 4;
    s->empty_at = s->n->now;
    s->empty_n = 1;
    return 1;
}

static void conn_input(struct n2net_sock *s, struct seg *g)
{
    uint32_t fin = (g->flags & F_FIN) != 0, old, edge;
    int bare = g->len == 0 && !(g->flags & (F_SYN | F_FIN)), empty = bare;

    if (g->flags & F_RST) {
        if (s->state == T_TIME_WAIT) return;    /* RFC 1337 */
        if (g->seq == s->rcv_nxt) {
            if (s->state == T_CLOSING || s->state == T_LAST_ACK) finish(s, 0);
            else finish(s, s->state == T_SYN_RCVD ? N2NET_ECONNREFUSED : N2NET_ECONNRESET);
        } else if (seq_lt(s->rcv_nxt, g->seq) && seq_lt(g->seq, s->rcv_adv) && answer_empty(s)) {
            send_ack(s);        /* prove that it is you */
        }
        return;
    }
    if (g->flags & F_SYN) {
        if (s->state != T_SYN_RCVD || g->seq != s->irs) {
            if (answer_empty(s)) send_ack(s);
            return;
        }
        if (!(g->flags & F_ACK) || g->ack != s->snd_max) {      /* our SYN-ACK was lost */
            send_syn(s);
            return;
        }
        g->seq++;               /* the other half of a simultaneous open */
    }
    if (!(g->flags & F_ACK)) return;

    /* Cut off what we already have and what does not fit in the window. */
    if (seq_lt(g->seq, s->rcv_nxt)) {
        old = s->rcv_nxt - g->seq;
        if (!empty || answer_empty(s)) s->ack_now = 1;
        if (old > 65535) {      /* older than any window: not even the ACK field counts (RFC 5961 5) */
            output(s);
            return;
        }
        if (old >= g->len + fin) {
            g->len = fin = 0;   /* nothing new, but the ACK field may be */
        } else {
            g->data += old;
            g->len -= old;
            g->seq += old;
        }
        bare = 0;
    }
    edge = s->rcv_adv;
    if (seq_lt(edge, g->seq)) {
        if (!empty || answer_empty(s)) s->ack_now = 1;
        output(s);
        return;
    }
    if (g->len > edge - g->seq && seq_le(s->rcv_nxt, g->seq)) {
        g->len = edge - g->seq;
        fin = 0;
        s->ack_now = 1;
    }

    if (s->state == T_SYN_RCVD) {
        if (g->ack != s->iss + 1) {
            refuse(s->n, g);
            return;
        }
        rtt_sample(s, g->ack);
        s->snd_una = g->ack;
        s->snd_wnd = g->wnd;
        s->max_wnd = max32(s->max_wnd, g->wnd);
        s->snd_wl1 = g->seq;
        s->snd_wl2 = g->ack;
        established(s);
    } else if (!ack_input(s, g, bare, empty)) {
        output(s);
        return;
    }
    if (s->fin_queued == 2) {
        if (s->state == T_FIN_WAIT_1) {
            s->state = T_FIN_WAIT_2;
            if (s->orphan) n2n_timer(s->n, &s->life, 4 * s->n->cfg.tcp_msl_ms);
        } else if (s->state == T_CLOSING) {
            enter_time_wait(s);
        } else if (s->state == T_LAST_ACK) {
            finish(s, 0);
            return;
        }
    }

    if (s->state == T_ESTABLISHED || s->state == T_FIN_WAIT_1 || s->state == T_FIN_WAIT_2) {
        if (g->len && s->orphan) {      /* nobody will ever read it (RFC 9293 3.6.1) */
            send_rst(s);
            finish(s, 0);
            return;
        }
        if (fin && !s->fin_seen) {
            s->fin_seen = 1;
            s->fin_seq = g->seq + g->len;
        }
        if (g->len) data_input(s, g->seq, g->data, g->len);
        if (s->fin_seen) {
            if (s->fin_seq == s->rcv_nxt) fin_input(s);
            else s->ack_now = 1;
        }
    } else if (s->state == T_TIME_WAIT && s->ack_now) {
        n2n_timer(s->n, &s->life, 2 * s->n->cfg.tcp_msl_ms);    /* a repeated FIN */
    }
    output(s);
}

void n2n_tcp_input(struct n2net *n, uint32_t src, uint32_t dst, const uint8_t *p, uint32_t len)
{
    struct seg g;
    struct n2net_sock *s, *l;
    uint32_t iss;

    if (len >= TCP_HLEN && n2n_fold(n2n_sum(n2n_pseudo(src, dst, PROTO_TCP, len), p, len)) != 0) {
        n->st.bad_checksum++;
        n->st.rx_dropped++;
        return;
    }
    if (!parse(p, len, &g)) {
        n->st.rx_dropped++;
        return;
    }
    g.src = src;
    g.dst = dst;
    n->st.tcp_rx++;
    iss = n2n_random(n);
    s = find_conn(n, dst, g.dport, src, g.sport);
    if (s && s->state == T_TIME_WAIT && (g.flags & (F_SYN | F_ACK | F_RST)) == F_SYN &&
        seq_lt(s->rcv_nxt, g.seq) && s->orphan && find_listener(n, dst, g.dport)) {
        /* The same port pair again: a new incarnation (RFC 9293 3.6.1), numbered past the old one */
        iss = s->snd_max + 65536 + (iss & 0xfffff);
        finish(s, 0);
        s = NULL;
    }
    if (s) {
        if (s->state == T_SYN_SENT) syn_sent_input(s, &g);
        else conn_input(s, &g);
        return;
    }
    l = find_listener(n, dst, g.dport);
    if (l) listen_input(l, &g, iss);
    else refuse(n, &g);
}

/* ---- errors from below ---- */

void n2n_tcp_error(struct n2net *n, uint32_t lip, uint32_t lport, uint32_t rip, uint32_t rport,
                   uint32_t seq, int err, int hard)
{
    struct n2net_sock *s = find_conn(n, lip, lport, rip, rport);
    (void)hard;
    /* Established connections survive all of them (RFC 5927 5.2). */
    if (s && s->state == T_SYN_SENT && seq == s->iss) finish(s, err);
}

void n2n_tcp_unreachable(struct n2net *n, uint32_t next_hop)
{
    struct n2net_sock *s;
    for (s = n->socks; s; s = s->next)
        if (s->type == N2NET_STREAM && !s->dead && s->state == T_SYN_SENT && !n2n_is_local(n, s->rip) &&
            n2n_next_hop(n, s->rip) == next_hop)
            finish(s, N2NET_EHOSTUNREACH);
}

void n2n_tcp_address_change(struct n2net *n)
{
    struct n2net_sock *s;
    for (s = n->socks; s; s = s->next)
        if (s->type == N2NET_STREAM && !s->dead && s->state >= T_SYN_SENT && !n2n_is_local(n, s->lip))
            finish(s, N2NET_ECONNRESET);
}

/* ---- the application's side ---- */

int n2n_tcp_connect(struct n2net_sock *s)
{
    s->iss = s->snd_una = s->snd_nxt = s->snd_max = n2n_random(s->n);
    s->mss = DEFAULT_MSS;
    s->rto = max32(RTO_INIT, s->n->cfg.tcp_rto_min_ms);
    s->srtt = s->rttvar = 0;
    s->retries = s->backoff = s->timing = 0;
    s->snd_wnd = 0;
    s->state = T_SYN_SENT;
    send_syn(s);
    arm(s);
    return N2NET_EAGAIN;
}

int n2n_tcp_send(struct n2net_sock *s, const uint8_t *buf, uint32_t len)
{
    uint32_t c;

    if (!ring_ready(s->n, &s->snd, s->n->cfg.tcp_sndbuf)) return N2NET_ENOBUFS;
    c = min32(len, s->snd.cap - s->snd.len);
    if (!c) return len ? N2NET_EAGAIN : 0;
    ring_put(&s->snd, s->snd.len, buf, c);
    s->snd.len += c;
    output(s);
    return (int)c;
}

int n2n_tcp_recv(struct n2net_sock *s, uint8_t *buf, uint32_t len)
{
    uint32_t c = min32(len, s->rcv.len), cap = s->n->cfg.tcp_rcvbuf;

    if (!c) return 0;
    ring_get(&s->rcv, 0, buf, c);
    ring_drop(&s->rcv, c);
    if ((s->state == T_ESTABLISHED || s->state == T_FIN_WAIT_1 || s->state == T_FIN_WAIT_2) &&
        seq_le(s->rcv_adv + min32(2 * s->mss, cap / 2), s->rcv_nxt + (cap - s->rcv.len)))
        send_ack(s);
    return (int)c;
}

static void queue_fin(struct n2net_sock *s)
{
    if (s->state == T_ESTABLISHED) s->state = T_FIN_WAIT_1;
    else if (s->state == T_CLOSE_WAIT) s->state = T_LAST_ACK;
    else return;
    s->fin_queued = 1;
    output(s);
}

void n2n_tcp_shutdown(struct n2net_sock *s, int how)
{
    if (how != N2NET_SHUT_WR) {
        s->rd_shut = 1;
        ring_drop(&s->rcv, s->rcv.len);
    }
    if (how != N2NET_SHUT_RD) queue_fin(s);
    wake(s);
}

void n2n_tcp_close(struct n2net_sock *s)
{
    struct n2net_sock *c;

    switch (s->state) {
    case T_LISTEN:
        for (c = s->n->socks; c; c = c->next) {
            if (c->dead || c->parent != s) continue;
            send_rst(c);
            finish(c, 0);
        }
        n2n_sock_free(s);
        return;
    case T_CLOSED:
    case T_SYN_SENT:
        timers_off(s);
        n2n_sock_free(s);
        return;
    case T_SYN_RCVD:
        send_rst(s);
        s->orphan = 1;
        finish(s, 0);
        return;
    default: break;
    }
    s->orphan = 1;
    if (s->rcv.len && s->state <= T_CLOSE_WAIT) {       /* lost data must not look like success */
        send_rst(s);
        finish(s, 0);
        return;
    }
    ring_free(s->n, &s->rcv);
    s->nooo = 0;
    if (s->state == T_FIN_WAIT_2) n2n_timer(s->n, &s->life, 4 * s->n->cfg.tcp_msl_ms);
    queue_fin(s);
}
