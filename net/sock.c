/* The non-blocking socket interface. */
#include "n2net_int.h"

#define PORT_MIN 49152u         /* ephemeral ports: 49152..65535 */
#define BACKLOG_MAX 64

struct n2net_sock *n2n_sock_new(struct n2net *n, int type)
{
    struct n2net_sock *s = n2n_alloc(n, (uint32_t)sizeof *s);
    if (!s) return NULL;
    s->n = n;
    s->type = (uint8_t)type;
    s->next = n->socks;
    n->socks = s;
    return s;
}

/* The memory stays until n2n_leave, so that nobody up the stack trips over it. */
void n2n_sock_free(struct n2net_sock *s)
{
    if (s->dead) return;
    s->dead = 1;
    s->state = T_CLOSED;
    s->rexmt.on = s->delack.on = s->life.on = 0;
    s->n->ndead++;
}

void n2n_sock_reap(struct n2net *n)
{
    struct n2net_sock **pp = &n->socks, *s;
    while ((s = *pp) != NULL) {
        if (!s->dead) {
            pp = &s->next;
            continue;
        }
        *pp = s->next;
        n2n_free_queue(n, &s->rxq);
        n2n_free(n, s->snd.buf);
        n2n_free(n, s->rcv.buf);
        n2n_free(n, s);
    }
    n->ndead = 0;
}

/* ---- ports ---- */

static int ips_overlap(uint32_t a, uint32_t b) { return !a || !b || a == b; }

/* Could s take this port? Connections on it do not matter with SO_REUSEADDR. */
static int port_free(const struct n2net_sock *s, uint32_t ip, uint32_t port)
{
    const struct n2net_sock *o;
    for (o = s->n->socks; o; o = o->next) {
        if (o == s || o->dead || o->type != s->type || !o->bound || o->lport != port) continue;
        if (!ips_overlap(o->lip, ip)) continue;
        if (!s->reuse) return 0;
        if (s->type == N2NET_DGRAM ? !o->reuse : o->state <= T_LISTEN) return 0;
    }
    return 1;
}

static int autobind(struct n2net_sock *s)
{
    uint32_t i;
    uint8_t reuse = s->reuse;
    if (s->bound) return 0;
    s->reuse = 0;               /* a port nobody has at all */
    for (i = 0; i < 65536u - PORT_MIN; i++) {
        uint32_t port = PORT_MIN + (s->n->next_port++ & (65535u - PORT_MIN));
        if (!port_free(s, s->lip, port)) continue;
        s->reuse = reuse;
        s->lport = (uint16_t)port;
        s->bound = 1;
        return 0;
    }
    s->reuse = reuse;
    return N2NET_EADDRINUSE;
}

/* ---- calls ---- */

int n2net_open(struct n2net *n, int type, struct n2net_sock **out)
{
    if (type != N2NET_STREAM && type != N2NET_DGRAM) return N2NET_EINVAL;
    *out = n2n_sock_new(n, type);
    return *out ? 0 : N2NET_ENOMEM;
}

void n2net_close(struct n2net_sock *s)
{
    struct n2net *n = s->n;
    n2n_enter(n);
    if (s->type == N2NET_STREAM) n2n_tcp_close(s);
    else n2n_sock_free(s);
    n2n_leave(n);
}

int n2net_bind(struct n2net_sock *s, uint32_t ip, uint16_t port)
{
    if (s->bound || s->state != T_CLOSED) return N2NET_EINVAL;
    if (ip && !n2n_is_local(s->n, ip) && !(s->type == N2NET_DGRAM && n2n_is_broadcast(s->n, ip)))
        return N2NET_EADDRNOTAVAIL;
    if (port && !port_free(s, ip, port)) return N2NET_EADDRINUSE;
    s->lip = ip;
    if (!port) return autobind(s);
    s->lport = port;
    s->bound = 1;
    return 0;
}

int n2net_listen(struct n2net_sock *s, int backlog)
{
    const struct n2net_sock *o;
    int r;
    if (s->type != N2NET_STREAM) return N2NET_EOPNOTSUPP;
    if ((s->state != T_CLOSED && s->state != T_LISTEN) || s->rip) return N2NET_EINVAL;
    r = autobind(s);
    if (r < 0) return r;
    for (o = s->n->socks; o; o = o->next)
        if (o != s && !o->dead && o->state == T_LISTEN && o->lport == s->lport && ips_overlap(o->lip, s->lip))
            return N2NET_EADDRINUSE;
    s->backlog = backlog < 1 ? 1 : backlog > BACKLOG_MAX ? BACKLOG_MAX : (uint32_t)backlog;
    s->state = T_LISTEN;
    return 0;
}

int n2net_accept(struct n2net_sock *s, struct n2net_sock **out, uint32_t *ip, uint16_t *port)
{
    struct n2net_sock *c = s->acceptq;
    if (s->type != N2NET_STREAM) return N2NET_EOPNOTSUPP;
    if (s->state != T_LISTEN) return N2NET_EINVAL;
    if (!c) return N2NET_EAGAIN;
    s->acceptq = c->acceptq_next;
    c->acceptq_next = c->parent = NULL;
    s->nchildren--;
    if (ip) *ip = c->rip;
    if (port) *port = c->rport;
    *out = c;
    return 0;
}

static int take_error(struct n2net_sock *s)
{
    int e = s->error;
    s->error = 0;
    return e;
}

static int tcp_connect(struct n2net_sock *s, uint32_t ip, uint16_t port)
{
    const struct n2net_sock *o;
    uint32_t src;
    int r, fresh = !s->bound;

    if (s->state == T_LISTEN) return N2NET_EOPNOTSUPP;
    if (s->connecting) {
        if (s->state == T_SYN_SENT || s->state == T_SYN_RCVD) return N2NET_EAGAIN;
        s->connecting = 0;
        if (s->state != T_CLOSED) return 0;
        s->rip = 0;             /* failed: may be tried again */
        if (s->auto_lip) s->lip = 0;
        r = take_error(s);
        if (r) return r;
    }
    if (s->state != T_CLOSED || s->rip) return N2NET_EISCONN;
    src = n2n_route(s->n, ip);
    if (!src || n2n_is_broadcast(s->n, ip)) return N2NET_ENETUNREACH;
    if (!port) return N2NET_ECONNREFUSED;
    if (s->lip && s->lip != src) return N2NET_EADDRNOTAVAIL;
    r = autobind(s);
    if (r < 0) return r;
    for (o = s->n->socks; o; o = o->next)
        if (o != s && !o->dead && o->type == N2NET_STREAM && o->state > T_LISTEN && o->lport == s->lport &&
            o->rport == port && o->rip == ip && o->lip == src)
            break;
    if (o) {
        if (fresh) s->bound = 0;
        return N2NET_EADDRINUSE;
    }
    s->auto_lip = s->lip == 0;
    s->lip = src;
    s->rip = ip;
    s->rport = port;
    s->connecting = 1;
    return n2n_tcp_connect(s);
}

static int udp_connect(struct n2net_sock *s, uint32_t ip, uint16_t port)
{
    uint32_t src = n2n_route(s->n, ip);
    int r;
    if (!src) return N2NET_ENETUNREACH;
    r = autobind(s);
    if (r < 0) return r;
    s->rip = ip;
    s->rport = port;
    return 0;
}

int n2net_connect(struct n2net_sock *s, uint32_t ip, uint16_t port)
{
    struct n2net *n = s->n;
    int r;
    n2n_enter(n);
    r = s->type == N2NET_STREAM ? tcp_connect(s, ip, port) : udp_connect(s, ip, port);
    if (r == N2NET_EAGAIN) {
        /* To ourselves the handshake ends here, and so does its wakeup: the
         * caller must not go to sleep to wait for it. */
        n2n_loop_run(n);
        r = tcp_connect(s, ip, port);
    }
    n2n_leave(n);
    return r;
}

static int tcp_send(struct n2net_sock *s, const void *buf, uint32_t len)
{
    if (s->error && !s->connecting) return take_error(s);
    switch (s->state) {
    case T_ESTABLISHED:
    case T_CLOSE_WAIT: return n2n_tcp_send(s, buf, len);
    case T_SYN_SENT:
    case T_SYN_RCVD: return N2NET_EAGAIN;
    case T_LISTEN: return N2NET_ENOTCONN;
    case T_CLOSED:
        if (!s->rip) return N2NET_ENOTCONN;
        return s->error ? take_error(s) : N2NET_EPIPE;
    default: return N2NET_EPIPE;
    }
}

static int udp_send(struct n2net_sock *s, const void *buf, uint32_t len, uint32_t ip, uint16_t port)
{
    uint32_t src;
    int r;
    if (s->error) return take_error(s);
    if (len > UDP_MAX) return N2NET_EMSGSIZE;
    if (!port) return N2NET_EINVAL;
    src = n2n_route(s->n, ip);
    if (!src) return N2NET_ENETUNREACH;
    r = autobind(s);
    if (r < 0) return r;
    if (s->lip && !n2n_is_broadcast(s->n, s->lip)) src = s->lip;
    r = n2n_udp_send(s->n, src, s->lport, ip, port, buf, len);
    return r < 0 ? r : (int)len;
}

int n2net_sendto(struct n2net_sock *s, const void *buf, uint32_t len, uint32_t ip, uint16_t port)
{
    struct n2net *n = s->n;
    int r;
    n2n_enter(n);
    if (s->type == N2NET_STREAM) r = s->rip ? N2NET_EISCONN : N2NET_ENOTCONN;
    else if (s->rip && (s->rip != ip || s->rport != port)) r = N2NET_EISCONN;
    else r = udp_send(s, buf, len, ip, port);
    n2n_leave(n);
    return r;
}

int n2net_send(struct n2net_sock *s, const void *buf, uint32_t len)
{
    struct n2net *n = s->n;
    int r;
    n2n_enter(n);
    if (s->type == N2NET_STREAM) r = tcp_send(s, buf, len);
    else r = s->rip ? udp_send(s, buf, len, s->rip, s->rport) : N2NET_EDESTADDRREQ;
    n2n_leave(n);
    return r;
}

/* Has everything the peer will ever send been read? */
static int at_eof(const struct n2net_sock *s)
{
    if (s->rd_shut) return 1;
    return s->state == T_CLOSE_WAIT || s->state == T_CLOSING || s->state == T_LAST_ACK ||
           s->state == T_TIME_WAIT || (s->state == T_CLOSED && s->rip);
}

static int tcp_recv(struct n2net_sock *s, void *buf, uint32_t len, uint32_t *ip, uint16_t *port)
{
    if (ip) *ip = s->rip;
    if (port) *port = s->rport;
    if (s->rcv.len) return n2n_tcp_recv(s, buf, len);
    if (s->state == T_LISTEN || (s->state == T_CLOSED && !s->rip)) return N2NET_ENOTCONN;
    if (s->error) return take_error(s);
    if (at_eof(s) || !len) return 0;
    return N2NET_EAGAIN;
}

static int udp_recv(struct n2net_sock *s, void *buf, uint32_t len, uint32_t *ip, uint16_t *port)
{
    struct pkt *p = s->rxq;
    uint32_t c;
    if (s->error) return take_error(s);
    if (!p) return s->rd_shut ? 0 : N2NET_EAGAIN;
    c = min32(len, p->len);     /* the rest of the datagram is lost */
    if (c) memcpy(buf, pkt_data(p), c);
    if (ip) *ip = p->src_ip;
    if (port) *port = p->src_port;
    s->rxq = p->next;
    s->rxq_bytes -= p->len + PKT_COST;
    n2n_free(s->n, p);
    return (int)c;
}

int n2net_recvfrom(struct n2net_sock *s, void *buf, uint32_t len, uint32_t *ip, uint16_t *port)
{
    struct n2net *n = s->n;
    int r;
    n2n_enter(n);
    r = s->type == N2NET_STREAM ? tcp_recv(s, buf, len, ip, port) : udp_recv(s, buf, len, ip, port);
    n2n_leave(n);
    return r;
}

int n2net_peek(const struct n2net_sock *s, uint32_t off, void *buf, uint32_t len)
{
    struct pkt *p = s->rxq;
    if (s->error || !p || off >= p->len) return 0;
    len = min32(len, p->len - off);
    memcpy(buf, pkt_data(p) + off, len);
    return (int)len;
}

int n2net_shutdown(struct n2net_sock *s, int how)
{
    struct n2net *n = s->n;
    int r = 0;
    if (how < N2NET_SHUT_RD || how > N2NET_SHUT_RDWR) return N2NET_EINVAL;
    n2n_enter(n);
    if (s->type == N2NET_STREAM) {
        if (s->state < T_ESTABLISHED) r = N2NET_ENOTCONN;
        else n2n_tcp_shutdown(s, how);
    } else if (!s->rip) {
        r = N2NET_ENOTCONN;
    } else if (how != N2NET_SHUT_WR) {
        s->rd_shut = 1;
        n2n_wake(n, s);
    }
    n2n_leave(n);
    return r;
}

int n2net_getsockname(struct n2net_sock *s, uint32_t *ip, uint16_t *port)
{
    *ip = s->lip;
    *port = s->lport;
    return 0;
}

int n2net_getpeername(struct n2net_sock *s, uint32_t *ip, uint16_t *port)
{
    if (!s->rip || (s->type == N2NET_STREAM && s->state < T_ESTABLISHED)) return N2NET_ENOTCONN;
    *ip = s->rip;
    *port = s->rport;
    return 0;
}

int n2net_setopt(struct n2net_sock *s, int level, int name, int value)
{
    if (level == N2NET_SOL_SOCKET && name == N2NET_SO_REUSEADDR) s->reuse = value != 0;
    else if (level == N2NET_IPPROTO_TCP && name == N2NET_TCP_NODELAY && s->type == N2NET_STREAM)
        s->nodelay = value != 0;
    else return N2NET_ENOPROTOOPT;
    return 0;
}

int n2net_getopt(struct n2net_sock *s, int level, int name, int *value)
{
    if (level == N2NET_SOL_SOCKET && name == N2NET_SO_REUSEADDR) *value = s->reuse;
    else if (level == N2NET_SOL_SOCKET && name == N2NET_SO_ERROR) *value = -take_error(s);
    else if (level == N2NET_IPPROTO_TCP && name == N2NET_TCP_NODELAY && s->type == N2NET_STREAM)
        *value = s->nodelay;
    else return N2NET_ENOPROTOOPT;
    return 0;
}

uint32_t n2net_pollbits(struct n2net_sock *s)
{
    uint32_t b = s->error ? N2NET_POLLERR | N2NET_POLLIN | N2NET_POLLOUT : 0;

    if (s->type == N2NET_DGRAM) return b | N2NET_POLLOUT | (s->rxq || s->rd_shut ? N2NET_POLLIN : 0);
    switch (s->state) {
    case T_LISTEN: return s->acceptq ? N2NET_POLLIN : 0;
    case T_SYN_SENT:
    case T_SYN_RCVD: return b;
    case T_ESTABLISHED:
    case T_CLOSE_WAIT:
        if (!s->snd.buf || s->snd.len < s->snd.cap) b |= N2NET_POLLOUT;
        break;
    case T_FIN_WAIT_1:
    case T_FIN_WAIT_2: b |= N2NET_POLLOUT; break;       /* writing fails at once */
    default: b |= N2NET_POLLOUT | N2NET_POLLHUP;
    }
    if (s->rcv.len || at_eof(s)) b |= N2NET_POLLIN;
    return b;
}

int n2net_tcp_state(const struct n2net_sock *s) { return s->state; }

int n2net_tcp_count(const struct n2net *n)
{
    const struct n2net_sock *s;
    int c = 0;
    for (s = n->socks; s; s = s->next) c += s->type == N2NET_STREAM && !s->dead && s->state > T_LISTEN;
    return c;
}
