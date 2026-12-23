/* Host test of kernel/socket.c, how much one recvfrom() returns. No program in the machine can
 * be sent a datagram of more than 1472 bytes yet (loopback refuses them and the emulator's
 * gateway makes no fragments), so here the socket layer runs on a stack that has them.
 * Built and run by `make -C kernel check`. */

/* The kernel's have 32-bit lengths: not the C library's. */
#define memcpy k_memcpy
#define memset k_memset
#include "../../kernel/socket.c"

int printf(const char *fmt, ...);
void *malloc(unsigned long n);
void free(void *p);

static int failures, checks;
#define EQ(a, b) do { long a_ = (long)(a), b_ = (long)(b); checks++; if (a_ != b_) { failures++; \
    printf("not ok %s:%d: %s = %ld, wanted %ld\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

/* ---- a stack whose sockets hold one datagram, or a stream of `len` bytes ---- */

static struct ksock { u32 len, at; int type; } sk;
static u32 arrives;             /* length of a datagram that comes while the caller sleeps */

static u8 byte(u32 i) { return (u8)((i * 2654435761u) >> 23); }

static int f_open(int type, struct ksock **out)
{
    sk.type = type;
    *out = &sk;
    return 0;
}
static void f_close(struct ksock *s) { s->len = 0; }
static int f_recv(struct ksock *s, void *buf, u32 n, struct n2d_sockaddr_in *from)
{
    u32 i, c = min_u32(n, s->len);
    if (from) from->sin_port = 7;
    if (!s->len) return -N2D_EAGAIN;
    for (i = 0; i < c; i++) ((u8 *)buf)[i] = byte(s->at + i);
    s->at += c;
    s->len = s->type == N2D_SOCK_DGRAM ? 0 : s->len - c;
    return (int)c;
}
static int f_peek(struct ksock *s, u32 off, void *buf, u32 n)
{
    u32 i, c = off < s->len ? min_u32(n, s->len - off) : 0;
    for (i = 0; i < c; i++) ((u8 *)buf)[i] = byte(s->at + off + i);
    return (int)c;
}
static const struct netstack fake = { .open = f_open, .close = f_close, .recv = f_recv, .peek = f_peek };

/* ---- the rest of the kernel ---- */

struct proc *cur;
static struct file the_file;
static u8 user[1 << 17];        /* user memory: address 0x1000 is user[0] */
static u32 blocks, bytes, largest_free = ~0u, bytes_asleep;

void *k_memcpy(void *d, const void *s, u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) ((u8 *)d)[i] = ((const u8 *)s)[i];
    return d;
}
void *k_memset(void *d, int c, u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) ((u8 *)d)[i] = (u8)c;
    return d;
}
void *kmalloc(u32 n)
{
    u32 *p;
    if (n > largest_free) return NULL;
    p = malloc(n + 16ul);
    p[0] = n;
    blocks++;
    bytes += n;
    return p + 4;
}
void kfree(void *p)
{
    if (!p) return;
    blocks--;
    bytes -= ((u32 *)p)[-4];
    free((u32 *)p - 4);
}
int user_range_ok(u32 ua, u32 n) { return ua >= 0x1000 && ua - 0x1000 <= sizeof user && n <= sizeof user - (ua - 0x1000); }
int copy_to_user(u32 ua, const void *s, u32 n)
{
    if (!user_range_ok(ua, n)) return -N2D_EFAULT;
    k_memcpy(user + (ua - 0x1000), s, n);
    return 0;
}
int copy_from_user(void *d, u32 ua, u32 n)
{
    if (!user_range_ok(ua, n)) return -N2D_EFAULT;
    k_memcpy(d, user + (ua - 0x1000), n);
    return 0;
}
int sleep_on(const void *chan)
{
    (void)chan;
    bytes_asleep = bytes;
    if (!arrives) return -N2D_EINTR;
    sk.len = arrives;
    sk.at = arrives = 0;
    return 0;
}
struct file *file_alloc(const struct fileops *ops, u32 flags)
{
    the_file.ops = ops;
    the_file.flags = flags;
    return &the_file;
}
int fd_install(struct file *f, u32 cloexec, u32 from) { (void)f; (void)cloexec; return (int)from + 3; }
struct file *fd_get(u32 fd) { return fd == 3 ? &the_file : NULL; }
void wakeup(const void *chan) { (void)chan; }
void poll_notify(void) {}
int sig_send(struct proc *p, int sig) { (void)p; (void)sig; return 0; }
int is_local(const struct file *f) { (void)f; return 0; }
int local_socket(u32 type) { (void)type; return -1; }
int local_bind(struct file *f, u32 a, u32 n) { (void)f; (void)a; (void)n; return -1; }
int local_listen(struct file *f, int n) { (void)f; (void)n; return -1; }
int local_accept(struct file *f) { (void)f; return -1; }
int local_connect(struct file *f, u32 a, u32 n) { (void)f; (void)a; (void)n; return -1; }
int sys_close_k(u32 fd) { (void)fd; return 0; }
int sys_read_k(u32 fd, u32 b, u32 n) { (void)fd; (void)b; (void)n; return -1; }
int sys_write_k(u32 fd, u32 b, u32 n) { (void)fd; (void)b; (void)n; return -1; }

/* ---- tests ---- */

static void has(u32 len)
{
    sk.len = len;
    sk.at = 0;
    k_memset(user, 0, sizeof user);
}

static u32 wrong(u32 n)
{
    u32 i, bad = 0;
    for (i = 0; i < n; i++) bad += user[i] != byte(i);
    return bad;
}

int main(void)
{
    static const u32 sizes[] = { 1, 1472, 4096, 4097, 9000, 65507 };
    u32 i;

    net_register(&fake);
    EQ(sys_socket_k(N2D_AF_INET, N2D_SOCK_DGRAM, 0), 3);
    for (i = 0; i < sizeof sizes / sizeof *sizes; i++) {
        has(sizes[i]);
        EQ(sys_recvfrom_k(3, 0x1000, sizeof user, 0, 0, 0), sizes[i]);
        EQ(wrong(sizes[i]), 0);
        EQ(user[sizes[i]], 0);
        EQ(blocks, 0);
    }
    has(9000);                          /* read() is the same call; the rest is the caller's loss */
    EQ(the_file.ops->read(&the_file, 0x1000, 5000), 5000);
    EQ(wrong(5000), 0);
    EQ(user[5000], 0);
    EQ(sk.len, 0);
    /* it arrives while we sleep, and meanwhile no buffer waits with us */
    has(0);
    arrives = 9000;
    EQ(sys_recvfrom_k(3, 0x1000, 65536, 0, 0, 0), 9000);
    EQ(wrong(9000), 0);
    EQ(bytes_asleep, 0);
    EQ(sys_recvfrom_k(3, 0x1000, 65536, 0, 0, 0), -N2D_EINTR);
    EQ(blocks, 0);
    /* Memory in pieces, none larger than a page: neither a short datagram for a large buffer nor the
     * longest one may be refused. poll() would go on saying that there is something to read, and what
     * came later would wait behind it for ever. */
    largest_free = PAGE_SIZE;
    for (i = 0; i < sizeof sizes / sizeof *sizes; i++) {
        has(sizes[i]);
        EQ(sys_recvfrom_k(3, 0x1000, 65536, 0, 0, 0), sizes[i]);
        EQ(wrong(sizes[i]), 0);
        EQ(user[sizes[i]], 0);
        EQ(sk.len, 0);
        EQ(blocks, 0);
    }
    has(0);                             /* with nothing there it waits; it does not fail */
    arrives = 9000;
    EQ(sys_recvfrom_k(3, 0x1000, 65536, 0, 0, 0), 9000);
    the_file.flags |= N2D_O_NONBLOCK;
    EQ(sys_recvfrom_k(3, 0x1000, 65536, 0, 0, 0), -N2D_EAGAIN);
    the_file.flags &= ~N2D_O_NONBLOCK;
    has(9000);                          /* without even a page: an error, and the datagram stays */
    largest_free = 0;
    EQ(sys_recvfrom_k(3, 0x1000, 65536, 0, 0, 0), -N2D_ENOMEM);
    EQ(sk.len, 9000);
    largest_free = ~0u;
    EQ(sys_recvfrom_k(3, 0x1000, sizeof user + 1, 0, 0, 0), -N2D_EFAULT);
    /* streams go on a page at a time: nothing is lost there */
    EQ(sys_socket_k(N2D_AF_INET, N2D_SOCK_STREAM, 0), 3);
    has(10000);
    EQ(sys_recvfrom_k(3, 0x1000, 65536, 0, 0, 0), 4096);
    EQ(sk.len, 10000 - 4096);
    EQ(wrong(4096), 0);
    EQ(blocks, 0);
    printf("sockrecv: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
