/* In-system kernel test suite. Prints TAP lines; every test runs in a child
 * process so that a crash is just a failed test. Usage: ktest quick|full|NAME */
#include "mini.h"

int do_illegal(void);
int do_ebreak(void);
int do_jump(u32 addr);
int do_load(u32 addr);
int do_priv(void);
int regs_spin(volatile int *flag);
int syscall_regs(void);

static int n2d, full;

static void fail(int line, const char *what, int v)
{
    dprint(1, "# line %d: %s (value %d)\n", line, what, v);
    sys_exit(1);
}

#define CHECK(e) do { if (!(e)) fail(__LINE__, #e, 0); } while (0)
#define EQ(e, want) do { int v_ = (int)(e); if (v_ != (int)(want)) fail(__LINE__, #e " == " #want, v_); } while (0)

/* Run fn in a child and return its raw status. */
static int in_child(void (*fn)(void))
{
    int st = -1, pid = sys_fork();
    if (pid == 0) {
        fn();
        sys_exit(0);
    }
    EQ(sys_wait4(pid, &st, 0), pid);
    return st;
}

static u8 pattern(u32 i, u32 seed) { return (u8)(i * 7 + (i >> 8) * 13 + seed); }
static void fill(u8 *p, u32 n, u32 seed) { u32 i; for (i = 0; i < n; i++) p[i] = pattern(i, seed); }
static int same(const u8 *p, u32 n, u32 seed)
{
    u32 i;
    for (i = 0; i < n; i++) if (p[i] != pattern(i, seed)) return 0;
    return 1;
}

static u32 kstat(const char *key)
{
    char b[512];
    u32 k = str_len(key), v = 0;
    int fd = sys_open("/dev/kstat", 0), n, i;
    n = sys_read(fd, b, sizeof b - 1);
    sys_close(fd);
    if (n < 0) return 0;
    b[n] = 0;
    for (i = 0; b[i]; i++)
        if ((i == 0 || b[i - 1] == '\n') && !memcmp(b + i, key, k) && b[i + (int)k] == ' ') {
            for (i += (int)k + 1; b[i] >= '0' && b[i] <= '9'; i++) v = v * 10 + (u32)(b[i] - '0');
            return v;
        }
    return 0;
}

#define RW (N2D_PROT_READ | N2D_PROT_WRITE)
#define ANON (N2D_MAP_PRIVATE | N2D_MAP_ANONYMOUS)
static u8 *map_anon(u32 len)
{
    u32 p = sys_mmap(0, len, RW, ANON, -1, 0);
    CHECK(!IS_ERR(p));
    return (u8 *)p;
}

/* ---- basics ---- */

static void t_ids(void)
{
    int p[2], pid, child, parent;
    CHECK(sys_getpid() > 1);
    CHECK(sys_getppid() > 1);
    EQ(sys_pipe2(p, 0), 0);
    pid = sys_fork();
    if (pid == 0) {
        child = sys_getpid();
        parent = sys_getppid();
        sys_write(p[1], &child, 4);
        sys_write(p[1], &parent, 4);
        sys_exit(0);
    }
    EQ(sys_read(p[0], &child, 4), 4);
    EQ(sys_read(p[0], &parent, 4), 4);
    EQ(child, pid);
    EQ(parent, sys_getpid());
}

static void t_uname(void)
{
    struct n2d_utsname u;
    EQ(SC1(SYS_uname, &u), 0);
    CHECK(str_eq(u.sysname, "N2D"));
    CHECK(str_eq(u.machine, "rv32ima"));
}

static void t_unknown_syscall(void)
{
    EQ(SC0(0), -N2D_ENOSYS);
    EQ(SC0(9999), -N2D_ENOSYS);
    EQ(SC0(0xffffffff), -N2D_ENOSYS);
}

static void t_sockets_absent(void)
{
    static const u16 calls[] = { SYS_bind, SYS_listen, SYS_accept, SYS_connect, SYS_getsockname, SYS_getpeername,
                                 SYS_sendto, SYS_recvfrom, SYS_setsockopt, SYS_getsockopt, SYS_shutdown };
    u32 i;
    if (SC3(SYS_socket, N2D_AF_INET, N2D_SOCK_STREAM, 0) >= 0) return;    /* a stack is present */
    EQ(SC3(SYS_socket, N2D_AF_INET, N2D_SOCK_STREAM, 0), -N2D_ENOSYS);
    for (i = 0; i < ARRAY_LEN(calls); i++) EQ(SC0(calls[i]), -N2D_ENOSYS);
}

static void t_syscall_regs(void) { EQ(syscall_regs(), 0); }

/* ---- memory ---- */

static u8 bss_area[20000];
static int data_word = 0x12345678;

static void t_bss_data(void)
{
    u32 i;
    for (i = 0; i < sizeof bss_area; i++) CHECK(bss_area[i] == 0);
    EQ(data_word, 0x12345678);
}

static void t_brk(void)
{
    u32 b0 = sys_brk(0), i;
    u8 *p = (u8 *)b0;
    CHECK(b0 > (u32)&data_word);
    EQ(sys_brk(b0 + 100000), b0 + 100000);
    for (i = 0; i < 100000; i++) CHECK(p[i] == 0);
    fill(p, 100000, 1);
    EQ(sys_brk(b0 + 10), b0 + 10);
    CHECK(same(p, 10, 1));
    EQ(sys_brk(b0 + 100000), b0 + 100000);
    CHECK(same(p, 10, 1));
    for (i = 10; i < 100000; i++) CHECK(p[i] == 0);
    EQ(sys_brk(b0), b0);
    EQ(sys_brk(1), b0);                     /* refused: unchanged */
    EQ(sys_brk(0x90000000), b0);
    EQ(sys_brk(b0 + 0x20000000), b0);       /* more than there is */
}

static volatile u32 fault_addr;          /* also read by signal handlers */
static void do_read(void) { sys_exit(*(volatile u8 *)fault_addr & 0); }
static void do_write(void) { *(volatile u8 *)fault_addr = 1; sys_exit(0); }
static void jump(void) { do_jump(fault_addr); }
static void load(void) { do_load(fault_addr); }
static void priv(void) { do_priv(); }
static void illegal(void) { do_illegal(); }
static void ebreak(void) { do_ebreak(); }

static void t_faults(void)
{
    static const u32 bad[] = { 0, 4, 0xfff, 0x7ffff000, 0x7fffffff, 0x80000000, 0x80001000, 0xc0100000, 0xd0000000, 0xf0004000, 0xffffffff, 0x40000000 };
    u32 i;
    for (i = 0; i < ARRAY_LEN(bad); i++) {
        fault_addr = bad[i];
        EQ(in_child(do_read), N2D_SIGSEGV);
        EQ(in_child(do_write), N2D_SIGSEGV);
        fault_addr &= ~3u;
        EQ(in_child(jump), N2D_SIGSEGV);
    }
    fault_addr = (u32)t_faults;             /* text is read-only */
    EQ(in_child(do_read), 0);
    EQ(in_child(do_write), N2D_SIGSEGV);
    fault_addr = (u32)bad;                  /* so is .rodata */
    EQ(in_child(do_write), N2D_SIGSEGV);
    fault_addr = (u32)&data_word;           /* data and stack are not executable */
    EQ(in_child(jump), N2D_SIGSEGV);
    fault_addr = (u32)&i & ~3u;
    EQ(in_child(jump), N2D_SIGSEGV);
    EQ(in_child(illegal), N2D_SIGILL);
    EQ(in_child(priv), N2D_SIGILL);
    EQ(in_child(ebreak), N2D_SIGTRAP);
}

static void t_misaligned(void)
{
    if (!n2d) return;                       /* QEMU performs misaligned accesses */
    fault_addr = (u32)&data_word + 1;
    EQ(in_child(load), N2D_SIGBUS);
}

static void t_mmap(void)
{
    u8 *p = map_anon(5 * 4096), *q;
    u32 i;
    for (i = 0; i < 5 * 4096; i++) CHECK(p[i] == 0);
    fill(p, 5 * 4096, 3);
    EQ(sys_munmap((u32)p + 2 * 4096, 4096), 0);     /* a hole in the middle */
    CHECK(same(p, 2 * 4096, 3));
    CHECK(p[3 * 4096] == pattern(3 * 4096, 3));
    fault_addr = (u32)p + 2 * 4096;
    EQ(in_child(do_read), N2D_SIGSEGV);
    fault_addr -= 1;
    EQ(in_child(do_write), 0);
    q = (u8 *)sys_mmap((u32)p + 2 * 4096, 4096, RW, ANON | N2D_MAP_FIXED, -1, 0);
    EQ(q, p + 2 * 4096);
    CHECK(q[0] == 0);
    q = (u8 *)sys_mmap((u32)p, 4096, N2D_PROT_READ, ANON | N2D_MAP_FIXED, -1, 0);    /* replace */
    EQ(q, p);
    CHECK(p[0] == 0);
    fault_addr = (u32)p;
    EQ(in_child(do_write), N2D_SIGSEGV);
    EQ(sys_munmap((u32)p, 5 * 4096), 0);
    EQ(sys_munmap((u32)p, 5 * 4096), 0);            /* nothing there: fine */
    fault_addr = (u32)sys_mmap(0, 4096, 0, ANON, -1, 0);
    EQ(in_child(do_read), N2D_SIGSEGV);

    EQ(sys_mmap(0, 0, RW, ANON, -1, 0), -N2D_EINVAL);
    EQ(sys_mmap(0, 4096, RW, N2D_MAP_ANONYMOUS, -1, 0), -N2D_EINVAL);
    EQ(sys_mmap(0, 4096, RW, N2D_MAP_PRIVATE, -1, 0), -N2D_EBADF);
    EQ(sys_mmap(1, 4096, RW, ANON | N2D_MAP_FIXED, -1, 0), -N2D_EINVAL);
    EQ(sys_mmap(0, 4096, RW, ANON | N2D_MAP_FIXED, -1, 0), -N2D_EINVAL);
    EQ(sys_mmap(0x80000000, 4096, RW, ANON | N2D_MAP_FIXED, -1, 0), -N2D_EINVAL);
    EQ(sys_mmap(0x7fff0000, 0x20000, RW, ANON | N2D_MAP_FIXED, -1, 0), -N2D_EINVAL);
    EQ(sys_mmap(0, 0x7fffffff, RW, ANON, -1, 0), -N2D_ENOMEM);
    EQ(sys_mmap(0, 0xfffff001, RW, ANON, -1, 0), -N2D_EINVAL);
    EQ(sys_munmap(1, 4096), -N2D_EINVAL);
    EQ(sys_munmap(0x7ffff000, 0x80000000), -N2D_EINVAL);
}

static void t_mmap_file(void)
{
    static u8 b[6000];
    int fd = sys_open("/tmp/mf", N2D_O_RDWR | N2D_O_CREAT | N2D_O_TRUNC);
    u8 *p;
    fill(b, sizeof b, 5);
    EQ(sys_write(fd, b, sizeof b), sizeof b);
    p = (u8 *)sys_mmap(0, 8192, RW, N2D_MAP_PRIVATE, fd, 0);
    CHECK(!IS_ERR(p));
    CHECK(same(p, sizeof b, 5));
    CHECK(p[6000] == 0 && p[8191] == 0);
    p[0] ^= 0xff;
    EQ(sys_lseek(fd, 0, 0), 0);
    EQ(sys_read(fd, b, 1), 1);
    CHECK(b[0] == pattern(0, 5));           /* private */
    EQ(sys_mmap(0, 4096, RW, N2D_MAP_SHARED, fd, 0), -N2D_ENODEV);
    sys_close(fd);
    EQ(sys_unlink("/tmp/mf"), 0);
}

static void t_mmap_shared(void)
{
    u32 a = sys_mmap(0, 8192, RW, N2D_MAP_SHARED | N2D_MAP_ANONYMOUS, -1, 0);
    volatile int *p = (volatile int *)a;
    int pid;
    CHECK(!IS_ERR(a));
    p[0] = 1;
    pid = sys_fork();
    if (pid == 0) {
        p[0] = 2;
        p[1024] = 3;
        sys_exit(0);
    }
    EQ(sys_wait4(pid, NULL, 0), pid);
    EQ(p[0], 2);
    EQ(p[1024], 3);
}

static int recurse(int n)
{
    volatile u8 frame[4000];
    frame[0] = (u8)n;
    frame[3999] = (u8)n;
    if (n == 0) return 0;
    return recurse(n - 1) + (frame[0] == (u8)n && frame[3999] == (u8)n);
}
static void overflow(void) { recurse(1000000); }

static void t_stack_growth(void)
{
    EQ(recurse(1500), 1500);                /* 6 MiB */
    EQ(in_child(overflow), N2D_SIGSEGV);
}

static void t_cow(void)
{
    u32 n = 64 * 4096, i;
    u8 *p = map_anon(n);
    int a[2], b[2], pid, st;
    char c;

    fill(p, n, 10);
    data_word = 5;
    EQ(sys_pipe2(a, 0), 0);
    EQ(sys_pipe2(b, 0), 0);
    pid = sys_fork();
    if (pid == 0) {
        CHECK(same(p, n, 10));
        for (i = 0; i < n; i += 8192) p[i] = 1;     /* child writes even pages */
        data_word = 6;
        sys_write(a[1], "x", 1);
        EQ(sys_read(b[0], &c, 1), 1);               /* parent has written odd pages */
        for (i = 0; i < n; i++) CHECK(p[i] == (i % 8192 ? pattern(i, 10) : 1));
        EQ(data_word, 6);
        sys_exit(42);
    }
    EQ(sys_read(a[0], &c, 1), 1);
    CHECK(same(p, n, 10));
    EQ(data_word, 5);
    for (i = 4096; i < n; i += 8192) p[i] = 2;
    sys_write(b[1], "x", 1);
    EQ(sys_wait4(pid, &st, 0), pid);
    EQ(st, 42 << 8);
    for (i = 0; i < n; i++) CHECK(p[i] == (i % 8192 == 4096 ? 2 : pattern(i, 10)));
}

/* The parent writes right after fork, with no switch of address space between:
 * the TLB must have forgotten that the pages were writable. */
static void t_cow_parent_first(void)
{
    u32 n = 8 * 4096, i;
    volatile u8 *p = map_anon(n);
    int round, pid, st;
    for (round = 0; round < 10; round++) {
        for (i = 0; i < n; i += 4096) p[i] = 1;
        pid = sys_fork();
        if (pid != 0)
            for (i = 0; i < n; i += 4096) p[i] = 2;
        else {
            for (i = 0; i < n; i += 4096) CHECK(p[i] == 1);
            sys_exit(0);
        }
        EQ(sys_wait4(pid, &st, 0), pid);
        EQ(st, 0);
    }
}

/* The kernel writes into a shared page on behalf of the process. */
static void t_cow_kernel_write(void)
{
    u8 *p = map_anon(8192);
    int fd = sys_open("/dev/zero", 0), f2, pid, st;
    fill(p, 8192, 20);
    f2 = sys_open("/tmp/ck", N2D_O_RDWR | N2D_O_CREAT | N2D_O_TRUNC);
    EQ(sys_write(f2, "abcdefgh", 8), 8);
    pid = sys_fork();
    if (pid == 0) {
        EQ(sys_read(fd, p, 100), 100);              /* copy_to_user path */
        sys_lseek(f2, 0, 0);
        EQ(sys_read(f2, p + 4092, 8), 8);           /* pinned pages, crossing */
        CHECK(p[0] == 0 && p[99] == 0 && p[100] == pattern(100, 20));
        CHECK(!memcmp(p + 4092, "abcdefgh", 8));
        sys_exit(0);
    }
    EQ(sys_wait4(pid, &st, 0), pid);
    EQ(st, 0);
    CHECK(same(p, 8192, 20));
    sys_unlink("/tmp/ck");
}

static void t_overcommit(void)
{
    /* Every successful mapping must be usable; fork must fail cleanly. */
    u32 avail = kstat("pages_available"), i, len = (avail * 6 / 10) * 4096;
    u8 *p = map_anon(len);
    EQ(sys_fork(), -N2D_ENOMEM);
    for (i = 0; i < len; i += 4096) p[i] = 1;
    EQ(sys_fork(), -N2D_ENOMEM);
    EQ(sys_mmap(0, len, RW, ANON, -1, 0), -N2D_ENOMEM);
    EQ(sys_munmap((u32)p, len), 0);
    EQ(in_child(t_uname), 0);
}

/* Memory that was granted stays usable whatever else is taken afterwards:
 * no mapping of any kind may eat into what others were promised. */
static void t_commit_readonly(void)
{
    u32 len = kstat("pages_available") / 2 * 4096, i, all, q;
    u8 *p = map_anon(len);
    all = kstat("pages_free") * 4096;
    q = sys_mmap(0, all, N2D_PROT_READ, ANON, -1, 0);
    if (!IS_ERR(q))
        for (i = 0; i < all; i += 4096) CHECK(((volatile u8 *)q)[i] == 0);
    for (i = 0; i < len; i += 4096) p[i] = 1;
}

/* Take everything there is, let the kernel allocate for itself through some
 * system call in a few processes, then use what was granted. */
static void commit_test(void (*grab)(void))
{
    int go[2], ready[2], hold[2], w;
    char c;
    u32 len, i;
    u8 *p;
    EQ(sys_pipe2(go, 0), 0);
    EQ(sys_pipe2(ready, 0), 0);
    EQ(sys_pipe2(hold, 0), 0);
    for (w = 0; w < 3; w++)
        if (sys_fork() == 0) {
            sys_close(hold[1]);
            sys_read(go[0], &c, 1);
            grab();
            sys_write(ready[1], &c, 1);
            sys_read(hold[0], &c, 1);       /* keep it all until the end */
            sys_exit(0);
        }
    len = kstat("pages_available") * 4096;
    while (IS_ERR(p = (u8 *)sys_mmap(0, len, RW, ANON, -1, 0))) len -= 4096;
    EQ(sys_write(go[1], "123", 3), 3);
    for (w = 0; w < 3; w++) EQ(sys_read(ready[0], &c, 1), 1);
    for (i = 0; i < len; i += 4096) p[i] = 1;
}

static void grab_pipes(void)
{
    int p[2];
    while (sys_pipe2(p, 0) == 0) {}
}

#define CM_NAME "/tmp/cm%d/a-name-that-makes-the-directory-entry-longer-than-sixty-four-bytes-%d"
static void grab_files(void)
{
    char name[128];
    int d, i, fd;
    for (d = 0; d < 100; d++) {
        snprint(name, sizeof name, "/tmp/cm%d", d);
        if (sys_mkdir(name) < 0) continue;      /* another process has it */
        for (i = 0; i < 100; i++) {
            snprint(name, sizeof name, CM_NAME, d, i);
            fd = sys_open(name, N2D_O_CREAT);
            if (fd < 0) return;
            sys_close(fd);
        }
    }
}

static void grab_datagrams(void)
{
    static u8 b[1400];
    struct n2d_sockaddr_in a;
    int i, k, fd;
    memset(&a, 0, sizeof a);
    a.sin_family = N2D_AF_INET;
    a.sin_addr.s_addr = 0x0100007f;
    for (i = 0; i < 40; i++) {
        a.sin_port = (u16)(1000 + i);
        fd = SC3(SYS_socket, N2D_AF_INET, N2D_SOCK_DGRAM, 0);
        if (fd < 0) return;
        SC3(SYS_bind, fd, &a, sizeof a);
        for (k = 0; k < 40; k++) SC6(SYS_sendto, fd, b, sizeof b, 0, &a, sizeof a);
    }
}

static void commit_pipes(void) { commit_test(grab_pipes); }
static void commit_files(void) { commit_test(grab_files); }
static void commit_datagrams(void) { commit_test(grab_datagrams); }
static void t_commit_pipes(void) { EQ(in_child(commit_pipes), 0); }
static void t_commit_datagrams(void) { EQ(in_child(commit_datagrams), 0); }
static void t_commit_files(void)
{
    int st = in_child(commit_files), d, i;
    char name[128];
    for (d = 0; d < 100; d++) {
        for (i = 0; i < 100; i++) {
            snprint(name, sizeof name, CM_NAME, d, i);
            if (sys_unlink(name) < 0) break;
        }
        snprint(name, sizeof name, "/tmp/cm%d", d);
        sys_rmdir(name);
    }
    EQ(st, 0);
}

/* The same for what needs no new file: more names for an old one, and the
 * table of a file's pages, which is large when one byte is written far out. */
static u8 *take_everything(u32 *len)
{
    u8 *p;
    *len = kstat("pages_available") * 4096;
    while (IS_ERR(p = (u8 *)sys_mmap(0, *len, RW, ANON, -1, 0))) *len -= 4096;
    return p;
}

static void commit_links(void)
{
    char file[128], name[128];
    u32 len, i, before;
    u8 *p = take_everything(&len);
    int d, k;
    before = kstat("pages_free");
    for (d = 0; d < 100; d++) {
        snprint(file, sizeof file, CM_NAME, d, 0);
        for (k = 1; k < 100; k++) {
            snprint(name, sizeof name, CM_NAME, d, k);
            if (SC6(SYS_linkat, N2D_AT_FDCWD, file, N2D_AT_FDCWD, name, 0, 0) < 0) break;
        }
    }
    CHECK((int)(before - kstat("pages_free")) < 16);    /* nothing was to be had */
    for (i = 0; i < len; i += 4096) p[i] = 1;
}

static void t_commit_links(void)
{
    char name[128];
    int d, i, st;
    for (d = 0; d < 100; d++) {
        snprint(name, sizeof name, "/tmp/cm%d", d);
        EQ(sys_mkdir(name), 0);
        snprint(name, sizeof name, CM_NAME, d, 0);
        i = sys_open(name, N2D_O_CREAT);
        CHECK(i >= 0);
        sys_close(i);
    }
    st = in_child(commit_links);
    for (d = 0; d < 100; d++) {
        for (i = 0; i < 100; i++) {
            snprint(name, sizeof name, CM_NAME, d, i);
            if (sys_unlink(name) < 0) break;
        }
        snprint(name, sizeof name, "/tmp/cm%d", d);
        sys_rmdir(name);
    }
    EQ(st, 0);
}

#define CM_FAR "/tmp/cm-far%d"
static void commit_far(void)
{
    char name[32];
    int fd[4], k;
    u32 len, i;
    u8 *p;
    for (k = 0; k < 4; k++) {
        snprint(name, sizeof name, CM_FAR, k);
        fd[k] = sys_open(name, N2D_O_CREAT | N2D_O_RDWR);
        CHECK(fd[k] >= 0);
    }
    p = take_everything(&len);
    for (k = 0; k < 4; k++) {
        sys_lseek(fd[k], 0x7ff00000, 0);
        sys_write(fd[k], "x", 1);
    }
    for (i = 0; i < len; i += 4096) p[i] = 1;
}

static void t_commit_far(void)
{
    char name[32];
    int st = in_child(commit_far), k;
    for (k = 0; k < 4; k++) {
        snprint(name, sizeof name, CM_FAR, k);
        sys_unlink(name);
    }
    EQ(st, 0);
}

/* A new name for a file is a new record of it, larger if the name is longer. */
static void long_name(char *b, int d, int k)
{
    u32 n;
    snprint(b, 64, "/tmp/cm%d/%d-", d, k);
    n = str_len(b);
    memset(b + n, 'n', 240);
    b[n + 240] = 0;
}

static void commit_rename(void)
{
    char from[128], to[320];
    u32 len, i, before;
    u8 *p = take_everything(&len);
    int d, k;
    before = kstat("pages_free");
    for (d = 0; d < 5; d++)
        for (k = 0; k < 100; k++) {
            snprint(from, sizeof from, CM_NAME, d, k);
            long_name(to, d, k);
            sys_rename(from, to);
        }
    CHECK((int)(before - kstat("pages_free")) < 16);
    for (i = 0; i < len; i += 4096) p[i] = 1;
}

static void t_commit_rename(void)
{
    char name[320];
    int d, k, fd = 0, st;
    for (d = 0; d < 5 && fd >= 0; d++) {
        snprint(name, sizeof name, "/tmp/cm%d", d);
        if (sys_mkdir(name) < 0) break;
        for (k = 0; k < 100; k++) {
            snprint(name, sizeof name, CM_NAME, d, k);
            fd = sys_open(name, N2D_O_CREAT);
            if (fd < 0) break;                  /* a small disk is full */
            sys_close(fd);
        }
    }
    st = in_child(commit_rename);
    for (d = 0; d < 5; d++) {
        for (k = 0; k < 100; k++) {
            snprint(name, sizeof name, CM_NAME, d, k);
            if (sys_unlink(name) == 0) continue;
            long_name(name, d, k);
            sys_unlink(name);
        }
        snprint(name, sizeof name, "/tmp/cm%d", d);
        sys_rmdir(name);
    }
    EQ(st, 0);
}

/* Unmapping the middle of an area leaves two: the second one needs a record,
 * and an area without access rights gives nothing back to pay for it. */
static void commit_holes(void)
{
    u32 n = 8000, len, i, before;
    u32 q = sys_mmap(0, 2 * n * 4096, 0, ANON, -1, 0);
    u8 *p;
    CHECK(!IS_ERR(q));
    p = take_everything(&len);
    before = kstat("pages_free");
    for (i = 0; i < n; i++) sys_munmap(q + (2 * i + 1) * 4096, 4096);
    CHECK((int)(before - kstat("pages_free")) < 16);
    for (i = 0; i < len; i += 4096) p[i] = 1;
}

static void t_commit_holes(void) { EQ(in_child(commit_holes), 0); }

/* Page tables are memory too: one page in each of many 4 MiB regions. */
static void t_commit_tables(void)
{
    int go[2], ready[2], hold[2], w, st;
    u32 len, i;
    u8 *p;
    char c;
    EQ(sys_pipe2(go, 0), 0);
    EQ(sys_pipe2(ready, 0), 0);
    EQ(sys_pipe2(hold, 0), 0);
    for (w = 0; w < 3; w++)
        if (sys_fork() == 0) {
            u32 n = 0;
            sys_close(hold[1]);
            for (i = 0x10000000; i < 0x70000000; i += 0x400000, n++)
                if (IS_ERR(sys_mmap(i, 4096, RW, ANON | N2D_MAP_FIXED, -1, 0))) break;
            sys_write(ready[1], &c, 1);
            sys_read(go[0], &c, 1);
            for (i = 0x10000000; n > 0; i += 0x400000, n--) *(volatile u32 *)i = 1;
            sys_write(ready[1], &c, 1);
            sys_read(hold[0], &c, 1);
            sys_exit(0);
        }
    for (w = 0; w < 3; w++) EQ(sys_read(ready[0], &c, 1), 1);
    len = kstat("pages_available") * 4096;
    while (IS_ERR(p = (u8 *)sys_mmap(0, len, RW, ANON, -1, 0))) len -= 4096;
    EQ(sys_write(go[1], "123", 3), 3);
    for (i = 0; i < len; i += 4096) p[i] = 1;
    sys_close(ready[1]);
    for (w = 0; w < 3; w++) EQ(sys_read(ready[0], &c, 1), 1);
    sys_close(hold[1]);
    for (w = 0; w < 3; w++) {
        CHECK(sys_wait4(-1, &st, 0) > 0);
        EQ(st, 0);
    }
}

/* Stopping and continuing a process is not a signal it handles: a call it was
 * blocked in goes on. */
static void t_stop_blocked(void)
{
    int p[2], pid, way, r;
    struct n2d_timespec ts;
    for (way = 0; way < 6; way++) {         /* 3..5: continued before it could stop */
        u32 t = now_ms();
        char c = 'x';
        EQ(sys_pipe2(p, 0), 0);
        pid = sys_fork();
        if (pid == 0) {
            struct n2d_pollfd pf;
            ts.tv_sec = 0;
            ts.tv_nsec = 60000000;
            pf.fd = p[0];
            pf.events = N2D_POLLIN;
            pf.revents = 0;
            if (way % 3 == 0) r = sys_read(p[0], &c, 1) == 1;
            else if (way % 3 == 1) r = SC3(SYS_poll, &pf, 1, 2000) == 1;
            else r = SC2(SYS_nanosleep, &ts, 0) == 0 && now_ms() - t >= 60;
            sys_exit(r ? 0 : 1);
        }
        msleep(10);
        sys_kill(pid, N2D_SIGSTOP);
        if (way < 3) msleep(10);
        sys_kill(pid, N2D_SIGCONT);
        msleep(10);
        EQ(sys_write(p[1], "y", 1), 1);
        EQ(sys_wait4(pid, &r, 0), pid);
        EQ(r, 0);
        sys_close(p[0]);
        sys_close(p[1]);
    }
}

/* A huge request must not take the machine away: others run, signals arrive. */
static void t_long_calls(void)
{
    u32 len = 16 << 20, way, t;
    int fd = sys_open("/dev/zero", 0), st, pid;
    u8 *p = map_anon(len);
    for (way = 0; way < 2; way++) {
        pid = sys_fork();
        if (pid == 0) {
            t = 0;
            if (way == 0) SC3(SYS_getrandom, p, len, 0);
            else while (sys_read(fd, p, len) == (int)len) t++;
            sys_exit(0);
        }
        t = now_ms();
        msleep(30);
        sys_kill(pid, N2D_SIGKILL);
        EQ(sys_wait4(pid, &st, 0), pid);
        EQ(st, N2D_SIGKILL);
        CHECK(now_ms() - t < 500);
    }
    sys_close(fd);
    sys_munmap((u32)p, len);
}

static void t_prot_none(void)
{
    fault_addr = sys_mmap(0, 4096, 0, N2D_MAP_SHARED | N2D_MAP_ANONYMOUS, -1, 0);
    CHECK(!IS_ERR(fault_addr));
    EQ(in_child(do_read), N2D_SIGSEGV);
    EQ(in_child(do_write), N2D_SIGSEGV);
    EQ(sys_munmap(fault_addr, 4096), 0);
}

/* ---- processes ---- */

static void t_exit_status(void)
{
    int i, st, pid;
    for (i = 0; i < 256; i += 51) {
        pid = sys_fork();
        if (pid == 0) sys_exit(i);
        EQ(sys_wait4(pid, &st, 0), pid);
        EQ(st, i << 8);
    }
    pid = sys_fork();
    if (pid == 0) SC1(SYS_exit_group, 0x1ff);
    EQ(sys_wait4(-1, &st, 0), pid);
    EQ(st, 0xff00);
}

static void t_wait(void)
{
    int a, b, st;
    EQ(sys_wait4(-1, &st, 0), -N2D_ECHILD);
    a = sys_fork();
    if (a == 0) { msleep(30); sys_exit(1); }
    b = sys_fork();
    if (b == 0) sys_exit(2);
    EQ(sys_wait4(a, &st, N2D_WNOHANG), 0);
    EQ(sys_wait4(a, &st, 0), a);            /* the slower one, by name */
    EQ(WCODE(st), 1);
    EQ(sys_wait4(a, &st, 0), -N2D_ECHILD);
    EQ(sys_wait4(-1, (int *)8, 0), -N2D_EFAULT);    /* and the child is still there */
    EQ(sys_wait4(-1, &st, 0), b);
    EQ(WCODE(st), 2);
    EQ(sys_wait4(-1, NULL, 0xff00), -N2D_EINVAL);
}

static void t_orphan(void)
{
    int p[2], pid, v;
    EQ(sys_pipe2(p, 0), 0);
    pid = sys_fork();
    if (pid == 0) {
        if (sys_fork() == 0) {
            while (sys_getppid() != 1) msleep(1);
            v = 1234;
            sys_write(p[1], &v, 4);
            sys_exit(0);
        }
        sys_exit(0);
    }
    EQ(sys_wait4(pid, NULL, 0), pid);
    EQ(sys_read(p[0], &v, 4), 4);
    EQ(v, 1234);
}

static void t_fork_storm(void)
{
    static int pids[200];
    int n = 0, i, p[2], err;
    char c;
    EQ(sys_pipe2(p, 0), 0);
    for (;;) {
        int pid = sys_fork();
        if (pid == 0) {
            sys_close(p[1]);
            sys_read(p[0], &c, 1);          /* until the parent closes */
            sys_exit(3);
        }
        if (pid < 0) {
            err = pid;
            break;
        }
        pids[n++] = pid;
        CHECK(n < 200);
    }
    CHECK(err == -N2D_EAGAIN || err == -N2D_ENOMEM);
    CHECK(n > 50);
    sys_close(p[1]);
    for (i = 0; i < n; i++) {
        int st;
        EQ(sys_wait4(pids[i], &st, 0), pids[i]);
        EQ(st, 3 << 8);
    }
}

static void t_fork_exit_loop(void)
{
    int i, st, rounds = full ? 2000 : 200;
    for (i = 0; i < rounds; i++) {
        int pid = sys_fork();
        if (pid == 0) sys_exit(i & 127);
        EQ(sys_wait4(pid, &st, 0), pid);
        EQ(st, (i & 127) << 8);
    }
}

static int spawn(const char *path, char **argv, char **envp)
{
    int st = -1, pid = sys_fork(), r;
    if (pid == 0) {
        r = sys_execve(path, argv, envp);
        sys_exit(100 - r);
    }
    EQ(sys_wait4(pid, &st, 0), pid);
    return st;
}

static char *av(char **v, const char *a, const char *b, const char *c, const char *d)
{
    v[0] = (char *)a;
    v[1] = (char *)b;
    v[2] = (char *)c;
    v[3] = (char *)d;
    v[4] = NULL;
    return v[0];
}

static void t_exec_args(void)
{
    char *a[5], *e[5];
    av(a, "/bin/ktest", "--args", "two words", "");
    av(e, "A=1", "B=two", NULL, NULL);
    EQ(spawn(a[0], a, e), 77 << 8);
}

static int child_args(int argc, char **argv, char **envp)
{
    CHECK(argc == 4 && argv[4] == NULL);
    CHECK(str_eq(argv[0], "/bin/ktest") && str_eq(argv[2], "two words") && str_eq(argv[3], ""));
    CHECK(envp == argv + argc + 1);
    CHECK(str_eq(envp[0], "A=1") && str_eq(envp[1], "B=two") && envp[2] == NULL);
    CHECK(((u32)argv & 15) == 4);           /* sp was 16-byte aligned at argc */
    return 77;
}

static void write_file(const char *path, const char *text, u32 mode)
{
    int fd = SC4(SYS_openat, N2D_AT_FDCWD, path, N2D_O_WRONLY | N2D_O_CREAT | N2D_O_TRUNC, mode);
    CHECK(fd >= 0);
    EQ(sys_write(fd, text, str_len(text)), str_len(text));
    sys_close(fd);
}

static void t_exec_errors(void)
{
    char *a[5];
    static char *big[600];
    static char longarg[1000];
    u32 i;
    av(a, "x", NULL, NULL, NULL);
    EQ(sys_execve("/bin/nothing", a, NULL), -N2D_ENOENT);
    EQ(sys_execve("", a, NULL), -N2D_ENOENT);
    EQ(sys_execve("/bin", a, NULL), -N2D_EACCES);
    EQ(sys_execve("/etc/motd", a, NULL), -N2D_EACCES);
    write_file("/tmp/junk", "this is not a program", 0755);
    EQ(sys_execve("/tmp/junk", a, NULL), -N2D_ENOEXEC);
    write_file("/tmp/junk", "", 0755);
    EQ(sys_execve("/tmp/junk", a, NULL), -N2D_ENOEXEC);
    write_file("/tmp/junk", "\177ELF\1\1\1", 0755);
    EQ(sys_execve("/tmp/junk", a, NULL), -N2D_ENOEXEC);
    write_file("/tmp/junk", "#!/tmp/junk\n", 0755);
    EQ(sys_execve("/tmp/junk", a, NULL), -N2D_ELOOP);
    write_file("/tmp/junk", "#!\n", 0755);
    EQ(sys_execve("/tmp/junk", a, NULL), -N2D_ENOEXEC);
    sys_unlink("/tmp/junk");
    memset(longarg, 'a', sizeof longarg - 1);
    for (i = 0; i < 599; i++) big[i] = longarg;
    EQ(sys_execve("/bin/hello", big, NULL), -N2D_E2BIG);
    EQ(sys_execve("/bin/hello", (char **)4, NULL), -N2D_EFAULT);
    a[1] = (char *)0x80000000;
    EQ(sys_execve("/bin/hello", a, NULL), -N2D_EFAULT);
    a[1] = NULL;
    EQ(sys_execve("/bin/hello", a, (char **)0xfffffffc), -N2D_EFAULT);
}

/* Corrupt ELF headers of a real program in many ways: never a panic. */
static void t_exec_mutated(void)
{
    static u8 img[32768];
    char *a[5];
    int fd = sys_open("/bin/hello", 0), n = sys_read(fd, img, sizeof img), i, rounds = full ? 600 : 60;
    u32 seed = 12345;
    sys_close(fd);
    CHECK(n > 1000 && n < (int)sizeof img);
    av(a, "x", NULL, NULL, NULL);
    for (i = 0; i < rounds; i++) {
        u32 at, k, old[3], pos[3];
        for (k = 0; k < 3; k++) {
            seed = seed * 1103515245 + 12345;
            at = (seed >> 8) % 212;             /* ELF header + program headers */
            pos[k] = at;
            old[k] = img[at];
            img[at] = (u8)(seed >> 20);
        }
        fd = SC4(SYS_openat, N2D_AT_FDCWD, "/tmp/mut", N2D_O_WRONLY | N2D_O_CREAT | N2D_O_TRUNC, 0755);
        EQ(sys_write(fd, img, (u32)n), n);
        sys_close(fd);
        fd = sys_fork();
        if (fd == 0) {
            sys_close(1);
            sys_execve("/tmp/mut", a, NULL);
            sys_exit(0);
        }
        /* it may even run and loop: give it a moment */
        msleep(2);
        sys_kill(fd, N2D_SIGKILL);
        EQ(sys_wait4(fd, NULL, 0), fd);
        for (k = 3; k-- > 0;) img[pos[k]] = (u8)old[k];
    }
    sys_unlink("/tmp/mut");
}

static void t_shebang(void)
{
    char *a[5];
    av(a, "script", "arg", NULL, NULL);
    EQ(spawn("/bin/script", a, NULL), 7 << 8);
    write_file("/tmp/s1", "#! /bin/ktest --shebang  \nrest\n", 0755);
    EQ(spawn("/tmp/s1", a, NULL), 78 << 8);
    sys_unlink("/tmp/s1");
}

static int child_shebang(int argc, char **argv)
{
    CHECK(argc == 4);
    CHECK(str_eq(argv[0], "/bin/ktest") && str_eq(argv[2], "/tmp/s1") && str_eq(argv[3], "arg"));
    return 78;
}

static void t_exec_fds(void)
{
    char *a[5], x[2];
    int k = sys_open("/etc/motd", 0), c = sys_open("/etc/motd", N2D_O_CLOEXEC);
    x[1] = 0;
    CHECK(k < 10 && c == k + 1);
    x[0] = (char)('0' + k);
    av(a, "/bin/ktest", "--fds", x, NULL);
    EQ(spawn(a[0], a, NULL), 79 << 8);
}

static int child_fds(char **argv)
{
    int k = argv[2][0] - '0';
    struct n2d_sigaction s;
    EQ(sys_fcntl(k, N2D_F_GETFD, 0), 0);
    EQ(sys_fcntl(k + 1, N2D_F_GETFD, 0), -N2D_EBADF);
    EQ(sys_sigaction(N2D_SIGUSR1, NULL, &s), 0);
    CHECK((u32)s.handler == N2D_SIG_DFL);
    return 79;
}

static void t_exec_storm(void)
{
    char *a[5];
    int i, rounds = full ? 300 : 40;
    int out = sys_dup(1), nul = sys_open("/dev/null", N2D_O_WRONLY);
    av(a, "/bin/hello", NULL, NULL, NULL);
    for (i = 0; i < rounds; i++) {
        int st;
        sys_dup3(nul, 1, 0);
        st = spawn(a[0], a, NULL);
        sys_dup3(out, 1, 0);
        EQ(st, 0);
    }
}

/* ---- files ---- */

static void t_file_io(void)
{
    static u8 b[10000], c[10000];
    struct n2d_stat st;
    int fd = sys_open("/tmp/f", N2D_O_RDWR | N2D_O_CREAT | N2D_O_TRUNC);
    fill(b, sizeof b, 1);
    EQ(sys_write(fd, b, sizeof b), sizeof b);
    EQ(sys_lseek(fd, 0, N2D_SEEK_CUR), sizeof b);
    EQ(sys_read(fd, c, 10), 0);
    EQ(sys_lseek(fd, 0, N2D_SEEK_SET), 0);
    EQ(sys_read(fd, c, sizeof c), sizeof c);
    CHECK(same(c, sizeof c, 1));
    EQ(sys_lseek(fd, -1, N2D_SEEK_SET), -N2D_EINVAL);
    EQ(sys_lseek(fd, 0, 7), -N2D_EINVAL);
    EQ(sys_lseek(fd, -100, N2D_SEEK_END), sizeof b - 100);
    EQ(sys_read(fd, c, 1000), 100);
    EQ(sys_lseek(fd, 20000, N2D_SEEK_SET), 20000);      /* hole */
    EQ(sys_write(fd, "z", 1), 1);
    EQ(sys_fstat(fd, &st), 0);
    EQ(st.st_size, 20001);
    EQ(st.st_mode, N2D_S_IFREG | 0644);
    EQ(st.st_nlink, 1);
    CHECK(st.st_mtime_sec >= 0x65000000);
    EQ(sys_lseek(fd, 15000, N2D_SEEK_SET), 15000);
    EQ(sys_read(fd, c, 10), 10);
    CHECK(c[0] == 0 && c[9] == 0);
    EQ(SC2(SYS_ftruncate, fd, 5), 0);
    EQ(SC2(SYS_ftruncate, fd, 50), 0);
    EQ(sys_lseek(fd, 0, 0), 0);
    EQ(sys_read(fd, c, 100), 50);
    CHECK(same(c, 5, 1) && c[5] == 0 && c[49] == 0);
    EQ(SC2(SYS_ftruncate, fd, -1), -N2D_EINVAL);
    EQ(SC1(SYS_fsync, fd), 0);
    EQ(SC0(SYS_sync), 0);
    sys_close(fd);
    fd = sys_open("/tmp/f", N2D_O_RDONLY);
    EQ(sys_write(fd, b, 1), -N2D_EBADF);
    EQ(SC2(SYS_ftruncate, fd, 0), -N2D_EINVAL);
    sys_close(fd);
    fd = sys_open("/tmp/f", N2D_O_WRONLY | N2D_O_APPEND);
    EQ(sys_read(fd, b, 1), -N2D_EBADF);
    EQ(sys_write(fd, "end", 3), 3);
    EQ(sys_lseek(fd, 0, N2D_SEEK_CUR), 53);
    sys_close(fd);
    fd = sys_open("/tmp/f", N2D_O_WRONLY | N2D_O_TRUNC);
    EQ(sys_fstat(fd, &st), 0);
    EQ(st.st_size, 0);
    sys_close(fd);
    EQ(sys_unlink("/tmp/f"), 0);
}

static void t_big_file(void)
{
    u32 n = full ? 8 << 20 : 1 << 20, i;
    u8 *p = map_anon(65536);
    int fd = sys_open("/tmp/big", N2D_O_RDWR | N2D_O_CREAT | N2D_O_TRUNC);
    for (i = 0; i < n; i += 65536) {
        fill(p, 65536, i >> 16);
        EQ(sys_write(fd, p, 65536), 65536);
    }
    sys_lseek(fd, 0, 0);
    for (i = 0; i < n; i += 65536) {
        EQ(sys_read(fd, p, 65536), 65536);
        CHECK(same(p, 65536, i >> 16));
    }
    sys_close(fd);
    EQ(sys_unlink("/tmp/big"), 0);
}

static void t_open_errors(void)
{
    static char longname[2000];
    int fd;
    EQ(sys_open("/nope", 0), -N2D_ENOENT);
    EQ(sys_open("", 0), -N2D_ENOENT);
    EQ(sys_open("/nope/x", N2D_O_CREAT), -N2D_ENOENT);
    EQ(sys_open("/etc/motd/x", 0), -N2D_ENOTDIR);
    EQ(sys_open("/etc/motd/", 0), -N2D_ENOTDIR);
    EQ(sys_open("/etc/motd/..", 0), -N2D_ENOTDIR);
    EQ(sys_open("/etc/motd", N2D_O_CREAT | N2D_O_EXCL), -N2D_EEXIST);
    EQ(sys_open("/etc/motd", N2D_O_DIRECTORY), -N2D_ENOTDIR);
    EQ(sys_open("/etc", N2D_O_WRONLY), -N2D_EISDIR);
    EQ(sys_open("/etc", N2D_O_CREAT), -N2D_EISDIR);
    EQ(sys_open("/etc/new/", N2D_O_CREAT | N2D_O_WRONLY), -N2D_EISDIR);
    EQ(sys_open("/etc/motd", 3), -N2D_EINVAL);
    memset(longname, 'n', sizeof longname - 1);
    EQ(sys_open(longname, 0), -N2D_ENAMETOOLONG);
    longname[300] = 0;
    EQ(sys_open(longname, N2D_O_CREAT), -N2D_ENAMETOOLONG);
    fd = sys_open("//etc///./../etc/motd", 0);
    CHECK(fd >= 0);
    EQ(SC4(SYS_openat, fd, "x", 0, 0), -N2D_ENOTDIR);
    EQ(SC4(SYS_openat, 99, "x", 0, 0), -N2D_EBADF);
    EQ(SC4(SYS_openat, 99, "/etc/motd", 0, 0), fd + 1);     /* absolute: dirfd unused */
}

static void t_dirs(void)
{
    char b[256];
    struct n2d_stat st;
    int fd, d;
    EQ(sys_mkdir("/tmp/d"), 0);
    EQ(sys_mkdir("/tmp/d"), -N2D_EEXIST);
    EQ(sys_mkdir("/"), -N2D_EEXIST);
    EQ(sys_mkdir("/tmp/d/e/"), 0);
    EQ(sys_stat("/tmp/d", &st), 0);
    EQ(st.st_mode, N2D_S_IFDIR | 0755);
    EQ(st.st_nlink, 3);
    EQ(sys_chdir("/tmp/d/e"), 0);
    EQ(sys_getcwd(b, sizeof b), 9 + 0 * st.st_ino);
    CHECK(str_eq(b, "/tmp/d/e"));
    EQ(sys_getcwd(b, 8), -N2D_ERANGE);
    EQ(sys_chdir(".."), 0);
    sys_getcwd(b, sizeof b);
    CHECK(str_eq(b, "/tmp/d"));
    fd = sys_open("f", N2D_O_CREAT | N2D_O_WRONLY);
    CHECK(fd >= 0);
    EQ(sys_chdir("f"), -N2D_ENOTDIR);
    EQ(sys_stat("/tmp/d/f", &st), 0);
    EQ(sys_rmdir("/tmp/d"), -N2D_ENOTEMPTY);
    EQ(sys_rmdir("/tmp/d/f"), -N2D_ENOTDIR);
    EQ(sys_unlink("/tmp/d/e"), -N2D_EISDIR);
    EQ(sys_unlink("/tmp/d/none"), -N2D_ENOENT);
    EQ(sys_rmdir("/dev"), -N2D_EBUSY);
    EQ(sys_rmdir("/"), -N2D_EBUSY);
    EQ(sys_unlink("/dev/null"), -N2D_EPERM);
    CHECK(sys_open("/dev/newfile", N2D_O_CREAT) == -N2D_EPERM);
    d = sys_open("/tmp/d", 0);
    CHECK(d >= 0);
    EQ(SC4(SYS_fstatat, d, "f", &st, 0), 0);
    EQ(SC3(SYS_mkdirat, d, "g", 0700), 0);
    EQ(sys_stat("/tmp/d/g/.", &st), 0);
    EQ(SC3(SYS_unlinkat, d, "g", N2D_AT_REMOVEDIR), 0);
    EQ(SC3(SYS_unlinkat, d, "f", 0), 0);
    EQ(sys_read(d, b, 10), -N2D_EISDIR);
    /* the current directory disappears */
    EQ(sys_chdir("/tmp/d/e"), 0);
    EQ(sys_rmdir("/tmp/d/e"), 0);
    EQ(sys_getcwd(b, sizeof b), -N2D_ENOENT);
    EQ(sys_open("x", N2D_O_CREAT), -N2D_ENOENT);
    EQ(sys_chdir(".."), 0);
    sys_getcwd(b, sizeof b);
    CHECK(str_eq(b, "/tmp/d"));
    EQ(sys_chdir("/"), 0);
    EQ(sys_getcwd(b, sizeof b), 2);
    EQ(sys_rmdir("/tmp/d"), 0);
    EQ(sys_chdir("/dev"), 0);
    sys_getcwd(b, sizeof b);
    CHECK(str_eq(b, "/dev"));
    EQ(sys_stat("../etc/motd", &st), 0);        /* up through a mount point */
}

static int count_entries(int fd, u32 bufsize, int remove)
{
    u32 words[150];                         /* aligned for the records */
    char *b = (char *)words, path[64];
    int n, count = 0;
    while ((n = sys_getdents(fd, b, bufsize)) > 0) {
        int at = 0;
        while (at < n) {
            struct n2d_dirent *d = (struct n2d_dirent *)(b + at);
            CHECK(d->d_reclen % 8 == 0 && d->d_reclen > 0 && d->d_ino != 0);
            if (d->d_name[0] != '.') {
                count++;
                if (remove) {
                    snprint(path, sizeof path, "/tmp/many/%s", d->d_name);
                    EQ(sys_unlink(path), 0);
                }
            }
            at += d->d_reclen;
        }
        EQ(at, n);
    }
    EQ(n, 0);
    return count;
}

static void t_getdents(void)
{
    char path[64];
    int i, fd;
    EQ(sys_mkdir("/tmp/many"), 0);
    for (i = 0; i < 100; i++) {
        snprint(path, sizeof path, "/tmp/many/file%d", i);
        fd = sys_open(path, N2D_O_CREAT | N2D_O_WRONLY);
        CHECK(fd >= 0);
        sys_close(fd);
    }
    fd = sys_open("/tmp/many", N2D_O_DIRECTORY);
    EQ(sys_getdents(fd, path, 8), -N2D_EINVAL);
    EQ(count_entries(fd, 40, 0), 100);
    EQ(sys_lseek(fd, 0, 0), 0);
    EQ(count_entries(fd, 600, 1), 100);         /* deleting while reading */
    sys_close(fd);
    EQ(sys_rmdir("/tmp/many"), 0);
    fd = sys_open("/etc/motd", 0);
    EQ(sys_getdents(fd, path, 64), -N2D_ENOTDIR);
}

static void t_unlink_open(void)
{
    u8 c[10];
    struct n2d_stat st;
    int fd = sys_open("/tmp/u", N2D_O_RDWR | N2D_O_CREAT);
    EQ(sys_write(fd, "0123456789", 10), 10);
    EQ(sys_unlink("/tmp/u"), 0);
    EQ(sys_open("/tmp/u", 0), -N2D_ENOENT);
    EQ(sys_fstat(fd, &st), 0);
    EQ(st.st_nlink, 0);
    sys_lseek(fd, 0, 0);
    EQ(sys_read(fd, c, 10), 10);
    CHECK(!memcmp(c, "0123456789", 10));
}

static void t_rename(void)
{
    struct n2d_stat a, b;
    char w[64];
    write_file("/tmp/r1", "one", 0644);
    write_file("/tmp/r2", "two!", 0644);
    EQ(sys_stat("/tmp/r1", &a), 0);
    EQ(sys_rename("/tmp/r1", "/tmp/r2"), 0);
    EQ(sys_stat("/tmp/r2", &b), 0);
    EQ(a.st_ino, b.st_ino);
    EQ(b.st_size, 3);
    EQ(sys_stat("/tmp/r1", &a), -N2D_ENOENT);
    EQ(sys_rename("/tmp/r1", "/tmp/r2"), -N2D_ENOENT);
    EQ(sys_rename("/tmp/r2", "/tmp/r2"), 0);
    EQ(sys_mkdir("/tmp/ra"), 0);
    EQ(sys_mkdir("/tmp/ra/b"), 0);
    EQ(sys_mkdir("/tmp/rc"), 0);
    EQ(sys_rename("/tmp/ra", "/tmp/ra/b/c"), -N2D_EINVAL);
    EQ(sys_rename("/tmp/r2", "/tmp/ra"), -N2D_EISDIR);
    EQ(sys_rename("/tmp/ra", "/tmp/r2"), -N2D_ENOTDIR);
    EQ(sys_rename("/tmp/rc", "/tmp/ra"), -N2D_ENOTEMPTY);
    EQ(sys_rename("/tmp/r2", "/dev/r2"), -N2D_EXDEV);
    EQ(sys_chdir("/tmp/ra/b"), 0);
    EQ(sys_rename("/tmp/ra", "/tmp/rc"), 0);        /* over an empty directory */
    sys_getcwd(w, sizeof w);
    CHECK(str_eq(w, "/tmp/rc/b"));                  /* follows the rename */
    EQ(sys_stat("/tmp/rc", &a), 0);
    EQ(a.st_nlink, 3);
    EQ(sys_rename("/tmp/rc/b", "/tmp/rb"), 0);
    EQ(sys_stat("..", &b), 0);
    sys_stat("/tmp", &a);
    EQ(a.st_ino, b.st_ino);
    EQ(sys_rmdir("/tmp/rb"), 0);
    EQ(sys_rmdir("/tmp/rc"), 0);
    EQ(sys_unlink("/tmp/r2"), 0);
}

static void t_fds(void)
{
    int a = sys_open("/etc/motd", 0), b, i, last = -1, n = 0;
    char c, d;
    b = sys_dup(a);
    EQ(b, a + 1);
    EQ(sys_read(a, &c, 1), 1);
    EQ(sys_lseek(b, 0, N2D_SEEK_CUR), 1);           /* shared offset */
    EQ(sys_dup3(a, 50, N2D_O_CLOEXEC), 50);
    EQ(sys_fcntl(50, N2D_F_GETFD, 0), N2D_FD_CLOEXEC);
    EQ(sys_fcntl(50, N2D_F_SETFD, 0), 0);
    EQ(sys_fcntl(50, N2D_F_GETFD, 0), 0);
    EQ(sys_dup3(a, a, 0), -N2D_EINVAL);
    EQ(sys_dup3(a, 5000, 0), -N2D_EBADF);
    EQ(sys_dup3(99, 3, 0), -N2D_EBADF);
    EQ(sys_fcntl(a, N2D_F_DUPFD, 60), 60);
    EQ(sys_fcntl(a, N2D_F_DUPFD, 100000), -N2D_EINVAL);
    EQ(sys_fcntl(a, 77, 0), -N2D_EINVAL);
    EQ(sys_fcntl(a, N2D_F_SETFL, N2D_O_NONBLOCK), 0);
    EQ(sys_fcntl(b, N2D_F_GETFL, 0), N2D_O_NONBLOCK);
    EQ(sys_close(50), 0);
    EQ(sys_close(50), -N2D_EBADF);
    EQ(sys_close(-1), -N2D_EBADF);
    while ((i = sys_dup(a)) >= 0) {
        last = i;
        n++;
    }
    EQ(i, -N2D_EMFILE);
    CHECK(n > 50 && last > 100);
    EQ(sys_open("/etc/motd", 0), -N2D_EMFILE);
    EQ(sys_pipe2(&n, 0), -N2D_EMFILE);
    /* inheritance: the child moves the shared offset */
    if (sys_fork() == 0) {
        sys_read(a, &d, 1);
        sys_exit(0);
    }
    sys_wait4(-1, NULL, 0);
    EQ(sys_lseek(a, 0, N2D_SEEK_CUR), 2);
}

static void t_dev(void)
{
    static const char *const absent[] = { "/dev/disk0", "/dev/fb0", "/dev/input", "/dev/audio" };
    u8 b[64], c[64];
    struct n2d_stat st;
    u32 i;
    int fd = sys_open("/dev/null", N2D_O_RDWR), tty = sys_open("/dev/console", N2D_O_RDWR);
    EQ(sys_write(fd, b, 64), 64);
    EQ(sys_read(fd, b, 64), 0);
    fd = sys_open("/dev/zero", 0);
    memset(b, 1, 64);
    EQ(sys_read(fd, b, 63), 63);
    CHECK(b[0] == 0 && b[62] == 0 && b[63] == 1);
    fd = sys_open("/dev/random", 0);
    EQ(sys_read(fd, b, 64), 64);
    EQ(SC3(SYS_getrandom, c, 64, 0), 64);
    CHECK(memcmp(b, c, 64) != 0);
    EQ(SC3(SYS_getrandom, c, 64, 0x1000), -N2D_EINVAL);
    EQ(sys_stat("/dev/null", &st), 0);
    EQ(st.st_mode & N2D_S_IFMT, N2D_S_IFCHR);
    EQ(sys_ioctl(fd, 1, 0), -N2D_ENOTTY);
    EQ(sys_lseek(tty, 0, 0), -N2D_ESPIPE);
    EQ(sys_ioctl(tty, N2D_IOC_TTY_GETMODE, (u32)b), 0);
    EQ(sys_ioctl(tty, 1234, (u32)b), -N2D_ENOTTY);
    i = 0x100;
    EQ(sys_ioctl(tty, N2D_IOC_TTY_SETMODE, (u32)&i), -N2D_EINVAL);
    if (!n2d)
        for (i = 0; i < ARRAY_LEN(absent); i++) {
            EQ(sys_open(absent[i], N2D_O_RDWR), -N2D_ENODEV);
            EQ(sys_stat(absent[i], &st), 0);
        }
}

/* ---- N2D devices: nothing to test on other machines ---- */

static void t_disk(void)
{
    static u32 a[512], b[512];
    int fd = sys_open("/dev/disk0", N2D_O_RDWR), end;
    struct n2d_stat st;
    if (fd == -N2D_ENODEV) return;
    CHECK(fd >= 0);
    end = sys_lseek(fd, 0, N2D_SEEK_END);
    CHECK(end > 4096 && end % 512 == 0);
    EQ(sys_fstat(fd, &st), 0);
    EQ(st.st_mode & N2D_S_IFMT, N2D_S_IFBLK);
    EQ(st.st_size, end);
    EQ(sys_read(fd, b, 512), 0);                    /* end of the device */
    EQ(sys_write(fd, b, 512), -N2D_ENOSPC);
    /* sectors 1-7 are unused by the image format */
    fill((u8 *)a, 2048, 11);
    EQ(sys_lseek(fd, 1024, 0), 1024);
    EQ(sys_write(fd, a, 2048), 2048);
    EQ(sys_lseek(fd, 1024, 0), 1024);
    EQ(sys_read(fd, b, 2048), 2048);
    CHECK(same((u8 *)b, 2048, 11));
    EQ(sys_lseek(fd, 1500, 0), 1500);               /* any offset, any length */
    EQ(sys_write(fd, "unaligned", 9), 9);
    EQ(sys_lseek(fd, 1024, 0), 1024);
    EQ(sys_read(fd, (u8 *)b + 1, 2000), 2000);
    CHECK(!memcmp((u8 *)b + 1 + 476, "unaligned", 9));
    CHECK(((u8 *)b)[1 + 475] == pattern(475, 11) && ((u8 *)b)[1 + 485] == pattern(485, 11));
    EQ(SC3(SYS_read, fd, 0x80000000, 512), -N2D_EFAULT);
}

static void t_fb(void)
{
    u32 m[2], w, i, p[16];
    volatile u32 *px;
    int fd = sys_open("/dev/fb0", N2D_O_RDWR), pid;
    if (fd == -N2D_ENODEV) return;
    CHECK(fd >= 0);
    EQ(sys_ioctl(fd, N2D_IOC_FB_GETMODE, (u32)m), 0);
    CHECK(m[0] >= 8 && m[1] >= 2);
    m[0] = 320; m[1] = 200;
    EQ(sys_ioctl(fd, N2D_IOC_FB_SETMODE, (u32)m), 0);
    EQ(sys_lseek(fd, 0, N2D_SEEK_END), 320 * 200 * 4);
    m[0] = 321;
    EQ(sys_ioctl(fd, N2D_IOC_FB_SETMODE, (u32)m), -N2D_EINVAL);
    EQ(sys_ioctl(fd, N2D_IOC_FB_SETMODE, 0x80000000), -N2D_EFAULT);
    m[0] = N2D_FB_DEFAULT_WIDTH; m[1] = N2D_FB_DEFAULT_HEIGHT;
    EQ(sys_ioctl(fd, N2D_IOC_FB_SETMODE, (u32)m), 0);
    w = sys_mmap(0, m[0] * m[1] * 4, RW, N2D_MAP_SHARED, fd, 0);
    CHECK(!IS_ERR(w));
    px = (volatile u32 *)w;
    for (i = 0; i < m[0] * m[1]; i++) px[i] = i * 0x010305 & 0xffffff;
    EQ(sys_ioctl(fd, N2D_IOC_FB_PRESENT, 0), 0);
    EQ(sys_lseek(fd, 4000, 0), 4000);
    EQ(sys_read(fd, p, 64), 64);
    for (i = 0; i < 16; i++) EQ(p[i], (1000 + i) * 0x010305 & 0xffffff);
    pid = sys_fork();                               /* the mapping is shared */
    if (pid == 0) {
        px[5] = 0xabcdef;
        sys_exit(0);
    }
    sys_wait4(pid, NULL, 0);
    EQ(px[5], 0xabcdef);
    /* a pixel buffer is also a valid system call buffer */
    EQ(sys_lseek(fd, 0, 0), 0);
    EQ(sys_read(fd, (void *)(w + 4096), 32), 32);
    EQ(px[1024 + 5], 0xabcdef);
    EQ(sys_mmap(0, N2D_FBMEM_SIZE + 4096, RW, N2D_MAP_SHARED, fd, 0), -N2D_EINVAL);
    EQ(sys_mmap(0, 4096, RW, N2D_MAP_PRIVATE, fd, 0), -N2D_ENODEV);
    EQ(sys_munmap(w, m[0] * m[1] * 4), 0);
}

static void t_audio(void)
{
    static u32 frames[4096];
    struct n2d_pollfd p;
    int fd = sys_open("/dev/audio", N2D_O_WRONLY), i, level;
    u32 t;
    if (fd == -N2D_ENODEV) return;
    CHECK(fd >= 0);
    EQ(sys_ioctl(fd, N2D_IOC_AUDIO_SETRATE, 12345), -N2D_EINVAL);
    EQ(sys_ioctl(fd, N2D_IOC_AUDIO_SETRATE, 22050), 0);
    EQ(sys_write(fd, frames, 6), -N2D_EINVAL);
    t = now_ms();
    for (i = 0; i < 6; i++) EQ(sys_write(fd, frames, sizeof frames), sizeof frames);
    t = now_ms() - t;
    /* 24576 frames, at most 8192 queued: the rest took their playing time */
    CHECK(t >= 730 && t < 1200);
    level = sys_ioctl(fd, N2D_IOC_AUDIO_LEVEL, 0);
    CHECK(level > 4000 && level <= N2D_AUDIO_FIFO_FRAMES);
    EQ(sys_fcntl(fd, N2D_F_SETFL, N2D_O_NONBLOCK), 0);
    while ((i = sys_write(fd, frames, sizeof frames)) > 0) {}
    EQ(i, -N2D_EAGAIN);
    p.fd = fd;
    p.events = N2D_POLLOUT;
    EQ(sys_poll(&p, 1, 0), 0);
    EQ(sys_poll(&p, 1, 1000), 1);
    CHECK(sys_ioctl(fd, N2D_IOC_AUDIO_LEVEL, 0) <= N2D_AUDIO_FIFO_FRAMES / 2);
}

/* A second file system: what differs from the root is covered here. */
/* A disk damaged on purpose by tests/kernel/run.py (hostile_disk). */
static void t_hostile(void)
{
    struct n2d_stat st;
    char w[64];

    if (sys_stat("/mnt/hostile", &st) < 0) return;
    /* a/self is a itself, a/up the root of the disk */
    EQ(sys_rename("/mnt/hostile/a/self/d", "/mnt/hostile/a/self/e"), -N2D_EIO);
    EQ(sys_stat("/mnt/hostile/a/self", &st), -N2D_EIO);
    EQ(sys_stat("/mnt/hostile/a/up", &st), -N2D_EIO);
    EQ(sys_rename("/mnt/hostile/a/d", "/mnt/hostile/a/e"), 0);
    EQ(sys_chdir("/mnt/hostile/a/e"), 0);
    EQ(sys_getcwd(w, sizeof w), 17);
    CHECK(str_eq(w, "/mnt/hostile/a/e"));
}

static void t_mnt(void)
{
    struct n2d_stat a, b;
    char w[64];
    int fd, hole;
    if (sys_stat("/mnt", &a) < 0) return;
    EQ(sys_stat("/", &b), 0);
    CHECK(a.st_dev != b.st_dev);
    EQ(sys_mkdir("/mnt/dir"), 0);
    EQ(sys_chdir("/mnt/dir"), 0);
    EQ(sys_getcwd(w, sizeof w), 9);
    CHECK(str_eq(w, "/mnt/dir"));
    fd = sys_open("f", N2D_O_CREAT | N2D_O_RDWR);
    CHECK(fd >= 0);
    EQ(sys_write(fd, "persistent", 10), 10);
    EQ(SC1(SYS_fsync, fd), 0);
    EQ(sys_rename("/mnt/dir/f", "/tmp/f"), -N2D_EXDEV);
    EQ(sys_stat("f", &a), 0);
    EQ(a.st_blocks, 8);
    hole = sys_open("hole", N2D_O_CREAT | N2D_O_RDWR);
    EQ(sys_lseek(hole, 1000000, 0), 1000000);
    EQ(sys_write(hole, "x", 1), 1);
    sys_close(hole);
    EQ(sys_stat("hole", &a), 0);
    EQ(a.st_blocks, 16);                            /* one of data and one of pointers */
    EQ(sys_unlink("hole"), 0);
    EQ(sys_unlink("f"), 0);
    EQ(sys_lseek(fd, 0, 0), 0);
    EQ(sys_read(fd, w, 64), 10);                    /* still there while open */
    sys_close(fd);
    EQ(sys_chdir("../.."), 0);
    EQ(sys_getcwd(w, sizeof w), 2);
    EQ(sys_rmdir("/mnt/dir"), 0);
    EQ(sys_rmdir("/mnt"), -N2D_EBUSY);
}

/* ---- links, attributes, processes ---- */

static int sys_link(const char *a, const char *b) { return (int)SC6(SYS_linkat, N2D_AT_FDCWD, a, N2D_AT_FDCWD, b, 0, 0); }
static int sys_chmod(const char *p, u32 mode) { return SC4(SYS_fchmodat, N2D_AT_FDCWD, p, mode, 0); }
static int sys_utimes(const char *p, const struct n2d_timespec *t) { return SC4(SYS_utimensat, N2D_AT_FDCWD, p, t, 0); }

static void t_link(void)
{
    struct n2d_stat a, b;
    char w[8];
    write_file("/tmp/l1", "link", 0644);
    EQ(sys_link("/tmp/l1", "/tmp/l2"), 0);
    EQ(sys_stat("/tmp/l1", &a), 0);
    EQ(sys_stat("/tmp/l2", &b), 0);
    EQ(a.st_ino, b.st_ino);
    EQ(b.st_nlink, 2);
    EQ(sys_link("/tmp/l1", "/tmp/l2"), -N2D_EEXIST);
    EQ(sys_link("/tmp/none", "/tmp/l3"), -N2D_ENOENT);
    EQ(sys_link("/tmp", "/tmp/l3"), -N2D_EPERM);
    EQ(sys_link("/tmp/l1", "/tmp/l3/"), -N2D_ENOENT);
    EQ(sys_link("/tmp/l1", "/dev/l3"), -N2D_EXDEV);
    EQ(sys_rename("/tmp/l1", "/tmp/l2"), 0);        /* two names of one file: nothing */
    EQ(sys_unlink("/tmp/l1"), 0);
    EQ(sys_stat("/tmp/l2", &b), 0);
    EQ(b.st_nlink, 1);
    EQ(sys_read(sys_open("/tmp/l2", 0), w, 8), 4);
    CHECK(!memcmp(w, "link", 4));
    EQ(sys_unlink("/tmp/l2"), 0);
}

static void t_attr(void)
{
    struct n2d_stat a;
    struct n2d_timespec t[2];
    int fd;
    write_file("/tmp/at", "#!/bin/echo\n", 0644);
    EQ(sys_chmod("/tmp/at", 0755), 0);
    EQ(sys_stat("/tmp/at", &a), 0);
    EQ(a.st_mode, N2D_S_IFREG | 0755);
    EQ(sys_chmod("/tmp/at", N2D_S_IFDIR | 04700), 0);       /* the type stays */
    EQ(sys_stat("/tmp/at", &a), 0);
    EQ(a.st_mode, N2D_S_IFREG | 04700);
    EQ(sys_chmod("/tmp/none", 0755), -N2D_ENOENT);
    EQ(sys_chmod("/dev/null", 0), -N2D_EPERM);
    memset(t, 0, sizeof t);
    t[0].tv_sec = 111;
    t[1].tv_sec = 222;
    EQ(sys_utimes("/tmp/at", t), 0);
    EQ(sys_stat("/tmp/at", &a), 0);
    EQ((int)a.st_mtime_sec, 222);
    t[0].tv_nsec = t[1].tv_nsec = N2D_UTIME_OMIT;
    EQ(sys_utimes("/tmp/at", t), 0);
    EQ(sys_stat("/tmp/at", &a), 0);
    EQ((int)a.st_mtime_sec, 222);
    t[1].tv_nsec = 1000000000;
    EQ(sys_utimes("/tmp/at", t), -N2D_EINVAL);
    EQ(sys_utimes("/tmp/at", (void *)8), -N2D_EFAULT);
    EQ(sys_utimes("/tmp/at", 0), 0);
    EQ(sys_stat("/tmp/at", &a), 0);
    CHECK((int)a.st_mtime_sec != 222);
    fd = sys_open("/tmp/at", N2D_O_RDWR);
    t[0].tv_nsec = t[1].tv_nsec = 0;
    EQ(SC4(SYS_utimensat, fd, 0, t, 0), 0);                 /* futimens */
    EQ(sys_fstat(fd, &a), 0);
    EQ((int)a.st_mtime_sec, 222);
    EQ(SC4(SYS_utimensat, 99, 0, t, 0), -N2D_EBADF);
    sys_close(fd);
    EQ(sys_unlink("/tmp/at"), 0);
}

static void t_statfs(void)
{
    struct n2d_statfs s;
    EQ(SC2(SYS_statfs, "/tmp", &s), 0);
    CHECK(s.f_bsize == 4096 && s.f_blocks > 0 && s.f_bfree <= s.f_blocks && s.f_ffree <= s.f_files);
    EQ(SC2(SYS_statfs, "/dev", &s), 0);
    EQ(s.f_blocks, 0);
    EQ(SC2(SYS_statfs, "/none", &s), -N2D_ENOENT);
    EQ(SC2(SYS_statfs, "/", 8), -N2D_EFAULT);
}

static void t_procinfo(void)
{
    struct n2d_procinfo p;
    int i, me = sys_getpid(), seen = 0, init = 0;
    for (i = 0; SC2(SYS_procinfo, i, &p) == 0; i++) {
        if (p.pid == 1) init = p.ppid == 0 && p.pages > 0;
        if (p.pid == me) seen = p.ppid == sys_getppid() && p.state == N2D_PS_RUNNING && p.pages > 0;
    }
    EQ(SC2(SYS_procinfo, i, &p), -N2D_ESRCH);
    EQ(SC2(SYS_procinfo, 0x7fffffff, &p), -N2D_ESRCH);
    CHECK(init && seen);
    EQ(SC2(SYS_procinfo, 0, 8), -N2D_EFAULT);
}

/* ---- pipes and poll ---- */

static void t_pipe(void)
{
    int p[2], st;
    char b[20];
    struct n2d_stat s;
    EQ(sys_pipe2(p, 0), 0);
    EQ(sys_write(p[1], "hello", 5), 5);
    EQ(sys_read(p[0], b, 3), 3);
    EQ(sys_read(p[0], b + 3, 10), 2);
    CHECK(!memcmp(b, "hello", 5));
    EQ(sys_read(p[1], b, 1), -N2D_EBADF);
    EQ(sys_write(p[0], b, 1), -N2D_EBADF);
    EQ(sys_lseek(p[0], 0, 0), -N2D_ESPIPE);
    EQ(sys_fstat(p[0], &s), 0);
    EQ(s.st_mode & N2D_S_IFMT, N2D_S_IFIFO);
    sys_write(p[1], "x", 1);
    sys_close(p[1]);
    EQ(sys_read(p[0], b, 10), 1);
    EQ(sys_read(p[0], b, 10), 0);           /* end of file */
    EQ(sys_pipe2(p, 0), 0);
    sys_close(p[0]);
    if (sys_fork() == 0) {
        sys_write(p[1], "x", 1);
        sys_exit(9);
    }
    sys_wait4(-1, &st, 0);
    EQ(st, N2D_SIGPIPE);
    on_signal(N2D_SIGPIPE, (void (*)(int))N2D_SIG_IGN, 0);
    EQ(sys_write(p[1], "x", 1), -N2D_EPIPE);
    EQ(sys_pipe2(p, 1), -N2D_EINVAL);
}

static void t_pipe_big(void)
{
    static u8 b[7001];
    int p[2], pid, st, n;
    u32 total = full ? 4000000 : 400000, at = 0, i;
    EQ(sys_pipe2(p, 0), 0);
    pid = sys_fork();
    if (pid == 0) {
        sys_close(p[0]);
        while (at < total) {
            u32 c = min_u32(total - at, 1 + at % 7001);
            for (i = 0; i < c; i++) b[i] = pattern(at + i, 9);
            EQ(sys_write(p[1], b, c), c);
            at += c;
        }
        sys_exit(5);
    }
    sys_close(p[1]);
    while ((n = sys_read(p[0], b, 1 + (at * 3) % 7001)) > 0) {
        for (i = 0; i < (u32)n; i++) CHECK(b[i] == pattern(at + i, 9));
        at += (u32)n;
    }
    EQ(n, 0);
    EQ(at, total);
    EQ(sys_wait4(pid, &st, 0), pid);
    EQ(st, 5 << 8);
}

/* Several writers of 512-byte records must never interleave. */
static void t_pipe_atomic(void)
{
    static u8 b[512];
    int p[2], w, i, n, got, count = 0;
    EQ(sys_pipe2(p, 0), 0);
    for (w = 0; w < 4; w++)
        if (sys_fork() == 0) {
            memset(b, 'a' + w, sizeof b);
            for (i = 0; i < 100; i++) EQ(sys_write(p[1], b, sizeof b), sizeof b);
            sys_exit(0);
        }
    sys_close(p[1]);
    for (;;) {
        for (got = 0; got < 512; got += n) {
            n = sys_read(p[0], b + got, 512u - (u32)got);
            if (n <= 0) break;
        }
        if (got == 0) break;
        EQ(got, 512);
        for (i = 1; i < 512; i++) CHECK(b[i] == b[0]);
        count++;
    }
    EQ(count, 400);
    for (w = 0; w < 4; w++) CHECK(sys_wait4(-1, NULL, 0) > 0);
}

static void t_nonblock(void)
{
    static u8 b[5000];
    int p[2], n = 0, r;
    EQ(sys_pipe2(p, N2D_O_NONBLOCK), 0);
    EQ(sys_read(p[0], b, 1), -N2D_EAGAIN);
    while ((r = sys_write(p[1], b, sizeof b)) > 0) n += r;
    EQ(r, -N2D_EAGAIN);
    CHECK(n >= 4096);
    EQ(sys_fcntl(p[0], N2D_F_SETFL, 0), 0);
    while (n > 0) {
        r = sys_read(p[0], b, sizeof b);
        CHECK(r > 0);
        n -= r;
    }
    EQ(n, 0);
}

static void t_poll(void)
{
    struct n2d_pollfd f[3];
    int p[2], q[2], pid;
    u32 t;
    char c;
    static u8 big[16384];
    EQ(sys_pipe2(p, 0), 0);
    EQ(sys_pipe2(q, 0), 0);
    f[0].fd = p[0]; f[0].events = N2D_POLLIN;
    f[1].fd = p[1]; f[1].events = N2D_POLLOUT;
    f[2].fd = -1; f[2].events = N2D_POLLIN; f[2].revents = 7;
    EQ(sys_poll(f, 3, 0), 1);
    EQ(f[0].revents, 0);
    EQ(f[1].revents, N2D_POLLOUT);
    EQ(f[2].revents, 0);
    t = now_ms();
    EQ(sys_poll(f, 1, 50), 0);
    CHECK(now_ms() - t >= 49);
    pid = sys_fork();
    if (pid == 0) {
        msleep(20);
        sys_write(p[1], "x", 1);
        sys_exit(0);
    }
    f[2].fd = q[0];
    f[1].fd = -1;
    EQ(sys_poll(f, 3, -1), 1);
    EQ(f[0].revents, N2D_POLLIN);
    EQ(sys_read(p[0], &c, 1), 1);
    sys_wait4(pid, NULL, 0);
    sys_close(p[1]);
    EQ(sys_poll(f, 1, -1), 1);
    EQ(f[0].revents, N2D_POLLHUP);
    f[0].fd = 77;
    EQ(sys_poll(f, 1, 0), 1);
    EQ(f[0].revents, N2D_POLLNVAL);
    EQ(sys_write(q[1], big, sizeof big), sizeof big);
    f[0].fd = q[1]; f[0].events = N2D_POLLOUT;
    EQ(sys_poll(f, 1, 0), 0);
    sys_close(q[0]);
    f[0].fd = q[1];
    EQ(sys_poll(f, 1, 0), 1);
    EQ(f[0].revents, N2D_POLLERR);
    t = now_ms();
    EQ(sys_poll(NULL, 0, 30), 0);
    CHECK(now_ms() - t >= 29);
    EQ(sys_poll(f, 100000, 0), -N2D_EINVAL);
}

/* ---- signals ---- */

static volatile int hits, last_sig, nested_bad;
static void count_sig(int s) { hits++; last_sig = s; }

static void t_signal(void)
{
    struct n2d_sigaction a;
    u32 set, old;
    EQ(on_signal(N2D_SIGUSR1, count_sig, 0), 0);
    EQ(sys_kill(sys_getpid(), N2D_SIGUSR1), 0);
    EQ(hits, 1);
    EQ(last_sig, N2D_SIGUSR1);
    EQ(sys_sigaction(N2D_SIGUSR1, NULL, &a), 0);
    CHECK(a.handler == count_sig && a.restorer == sig_restorer);
    /* blocked: delivered once, on unblock */
    set = 1u << (N2D_SIGUSR1 - 1);
    EQ(sys_sigprocmask(N2D_SIG_BLOCK, &set, &old), 0);
    EQ(old, 0);
    sys_kill(sys_getpid(), N2D_SIGUSR1);
    sys_kill(sys_getpid(), N2D_SIGUSR1);
    EQ(hits, 1);
    EQ(sys_sigprocmask(N2D_SIG_UNBLOCK, &set, &old), 0);
    EQ(old, set);
    EQ(hits, 2);
    /* ignored */
    on_signal(N2D_SIGUSR1, (void (*)(int))N2D_SIG_IGN, 0);
    sys_kill(sys_getpid(), N2D_SIGUSR1);
    EQ(hits, 2);
    /* default-ignored */
    sys_kill(sys_getpid(), N2D_SIGCHLD);
    /* limits */
    EQ(on_signal(N2D_SIGKILL, count_sig, 0), -N2D_EINVAL);
    EQ(on_signal(N2D_SIGSTOP, count_sig, 0), -N2D_EINVAL);
    EQ(on_signal(0, count_sig, 0), -N2D_EINVAL);
    EQ(on_signal(32, count_sig, 0), -N2D_EINVAL);
    EQ(sys_kill(sys_getpid(), 32), -N2D_EINVAL);
    EQ(sys_kill(sys_getpid(), 0), 0);
    EQ(sys_kill(29999, N2D_SIGTERM), -N2D_ESRCH);
    set = 0xffffffff;
    EQ(sys_sigprocmask(N2D_SIG_SETMASK, &set, NULL), 0);
    EQ(sys_sigprocmask(N2D_SIG_SETMASK, NULL, &old), 0);
    EQ(old, ~((1u << 8) | (1u << 18)));     /* KILL and STOP cannot be blocked */
    EQ(sys_sigprocmask(9, &set, NULL), -N2D_EINVAL);
    EQ(sys_kill(1, N2D_SIGKILL), 0);        /* init shrugs it off */
}

static void nested(int s)
{
    /* both signals are blocked here (own number + mask) */
    int before = hits;
    (void)s;
    sys_kill(sys_getpid(), N2D_SIGUSR1);
    sys_kill(sys_getpid(), N2D_SIGUSR2);
    if (hits != before) nested_bad = 1;
}

static void t_signal_mask(void)
{
    int st;
    on_signal(N2D_SIGUSR2, count_sig, 0);
    on_signal(N2D_SIGUSR1, nested, 1u << (N2D_SIGUSR2 - 1));
    if (sys_fork() == 0) {
        on_signal(N2D_SIGTERM, count_sig, 0);
        on_signal(N2D_SIGHUP, nested, (1u << (N2D_SIGUSR2 - 1)) | (1u << (N2D_SIGUSR1 - 1)));
        on_signal(N2D_SIGUSR1, count_sig, 0);
        sys_kill(sys_getpid(), N2D_SIGHUP);
        EQ(nested_bad, 0);
        EQ(hits, 2);                        /* both ran after the handler returned */
        sys_exit(0);
    }
    CHECK(sys_wait4(-1, &st, 0) > 0);
    EQ(st, 0);
}

/* Several signals become deliverable at once: all handlers run before the
 * interrupted code continues. */
static void t_signal_stack(void)
{
    u32 set = (1u << (N2D_SIGUSR1 - 1)) | (1u << (N2D_SIGUSR2 - 1)) | (1u << (N2D_SIGTERM - 1)), none = 0;
    on_signal(N2D_SIGUSR1, count_sig, 0);
    on_signal(N2D_SIGUSR2, count_sig, 0);
    on_signal(N2D_SIGTERM, count_sig, 0xffffffff);
    sys_sigprocmask(N2D_SIG_SETMASK, &set, NULL);
    sys_kill(sys_getpid(), N2D_SIGTERM);
    sys_kill(sys_getpid(), N2D_SIGUSR2);
    sys_kill(sys_getpid(), N2D_SIGUSR1);
    EQ(hits, 0);
    sys_sigprocmask(N2D_SIG_SETMASK, &none, NULL);
    EQ(hits, 3);
    EQ(last_sig, N2D_SIGUSR1);              /* pushed first, so it runs last */
    EQ(sys_sigprocmask(N2D_SIG_SETMASK, NULL, &set), 0);
    EQ(set, 0);
}

static void t_kill_child(void)
{
    static const int sigs[] = { N2D_SIGTERM, N2D_SIGKILL, N2D_SIGINT, N2D_SIGUSR1 };
    u32 i;
    int st, pid;
    for (i = 0; i < 4; i++) {
        pid = sys_fork();
        if (pid == 0) for (;;) {}           /* spinning, never enters the kernel */
        msleep(5);
        EQ(sys_kill(pid, sigs[i]), 0);
        EQ(sys_wait4(pid, &st, 0), pid);
        EQ(st, sigs[i]);
        pid = sys_fork();
        if (pid == 0) for (;;) msleep(1000);        /* sleeping */
        msleep(5);
        EQ(sys_kill(pid, sigs[i]), 0);
        EQ(sys_wait4(pid, &st, 0), pid);
        EQ(st, sigs[i]);
    }
}

static void t_eintr(void)
{
    struct n2d_timespec req, rem;
    int p[2], me = sys_getpid(), i, pid;
    char c;
    on_signal(N2D_SIGUSR1, count_sig, 0);
    EQ(sys_pipe2(p, 0), 0);
    pid = sys_fork();
    if (pid == 0) {
        for (i = 0; i < 4; i++) {
            msleep(20);
            sys_kill(me, N2D_SIGUSR1);
        }
        msleep(20);
        sys_exit(0);
    }
    req.tv_sec = 100;
    req.tv_nsec = 0;
    EQ(sys_nanosleep(&req, &rem), -N2D_EINTR);
    CHECK(rem.tv_sec == 99);
    EQ(sys_read(p[0], &c, 1), -N2D_EINTR);
    EQ(sys_poll(NULL, 0, -1), -N2D_EINTR);
    EQ(sys_wait4(-1, NULL, 0), -N2D_EINTR);
    EQ(hits, 4);
    EQ(sys_wait4(-1, NULL, 0), pid);
}

static volatile int flag;
static void set_flag(int s) { (void)s; flag = 1; }
static void t_signal_regs(void)
{
    int me = sys_getpid(), i;
    on_signal(N2D_SIGUSR1, set_flag, 0);
    for (i = 0; i < 5; i++) {
        flag = 0;
        if (sys_fork() == 0) {
            msleep(3);
            sys_kill(me, N2D_SIGUSR1);
            sys_exit(0);
        }
        EQ(regs_spin(&flag), 0);
        sys_wait4(-1, NULL, 0);
    }
}

static void segv_fix(int s)
{
    /* make the faulting address valid, then return and retry */
    hits++;
    if (s != N2D_SIGSEGV || hits > 3) sys_exit(50);
    sys_mmap(fault_addr, 4096, RW, ANON | N2D_MAP_FIXED, -1, 0);
}
static void bad_stack(void)
{
    on_signal(N2D_SIGSEGV, count_sig, 0);
    overflow();                             /* no room for the handler's frame */
}
static void bad_return(void)
{
    SC0(SYS_sigreturn);
    sys_exit(1);
}
static void fault_blocked(void)
{
    u32 all = 0xffffffff;
    sys_sigprocmask(N2D_SIG_SETMASK, &all, NULL);
    *(volatile int *)0 = 1;
}
static void t_signal_fault(void)
{
    on_signal(N2D_SIGSEGV, segv_fix, 0);
    fault_addr = 0x30000000;
    *(volatile int *)fault_addr = 17;
    EQ(*(volatile int *)fault_addr, 17);
    EQ(hits, 1);
    EQ(in_child(bad_stack), N2D_SIGSEGV);
    on_signal(N2D_SIGSEGV, (void (*)(int))N2D_SIG_DFL, 0);
    EQ(in_child(bad_return), N2D_SIGSEGV);
    EQ(in_child(fault_blocked), N2D_SIGSEGV);
}

static void t_stop_cont(void)
{
    u32 a = sys_mmap(0, 4096, RW, N2D_MAP_SHARED | N2D_MAP_ANONYMOUS, -1, 0);
    volatile u32 *n = (volatile u32 *)a;
    u32 v;
    int st, pid = sys_fork();
    if (pid == 0) for (;;) ++*n;
    msleep(30);
    sys_kill(pid, N2D_SIGSTOP);
    msleep(20);
    v = *n;
    CHECK(v > 0);
    msleep(30);
    EQ(*n, v);
    sys_kill(pid, N2D_SIGTERM);             /* pending while stopped */
    msleep(10);
    EQ(sys_wait4(pid, &st, N2D_WNOHANG), 0);
    sys_kill(pid, N2D_SIGCONT);
    EQ(sys_wait4(pid, &st, 0), pid);
    EQ(st, N2D_SIGTERM);
    pid = sys_fork();
    if (pid == 0) for (;;) ++*n;
    sys_kill(pid, N2D_SIGSTOP);
    msleep(10);
    sys_kill(pid, N2D_SIGKILL);             /* kills even when stopped */
    EQ(sys_wait4(pid, &st, 0), pid);
    EQ(st, N2D_SIGKILL);
}

static void t_sigchld(void)
{
    int i, pid;
    on_signal(N2D_SIGCHLD, count_sig, 0);
    for (i = 1; i <= 3; i++) {
        pid = sys_fork();
        if (pid == 0) sys_exit(0);
        while (hits < i) msleep(1);
        EQ(last_sig, N2D_SIGCHLD);
        EQ(sys_wait4(-1, NULL, N2D_WNOHANG), pid);
    }
}

/* ---- time and scheduling ---- */

static void t_time(void)
{
    struct n2d_timespec a, b, r;
    u32 t, i;
    EQ(sys_clock(N2D_CLOCK_REALTIME, &r), 0);
    CHECK(r.tv_sec >= 0x65000000);
    EQ(sys_clock(7, &r), -N2D_EINVAL);
    sys_clock(N2D_CLOCK_MONOTONIC, &a);
    for (i = 0; i < 1000; i++) {
        sys_clock(N2D_CLOCK_MONOTONIC, &b);
        CHECK(b.tv_nsec >= 0 && b.tv_nsec < 1000000000);
        CHECK(b.tv_sec > a.tv_sec || (b.tv_sec == a.tv_sec && b.tv_nsec >= a.tv_nsec));
        a = b;
    }
    for (i = 1; i <= 64; i *= 4) {
        t = now_ms();
        EQ(msleep(i), 0);
        t = now_ms() - t;
        CHECK(t + 1 >= i);
        CHECK(t < i + 500);                 /* generous: the host may be busy */
    }
    a.tv_sec = 0;
    a.tv_nsec = 1000000000;
    EQ(sys_nanosleep(&a, NULL), -N2D_EINVAL);
    a.tv_nsec = -1;
    EQ(sys_nanosleep(&a, NULL), -N2D_EINVAL);
    a.tv_sec = -1;
    a.tv_nsec = 0;
    EQ(sys_nanosleep(&a, NULL), -N2D_EINVAL);
    a.tv_sec = 0;
    EQ(sys_nanosleep(&a, NULL), 0);
}

static void t_sleep_order(void)
{
    int p[2], i;
    char b[8];
    EQ(sys_pipe2(p, 0), 0);
    for (i = 0; i < 5; i++)
        if (sys_fork() == 0) {
            msleep((u32)(250 - i * 50));
            b[0] = (char)('0' + i);
            sys_write(p[1], b, 1);
            sys_exit(0);
        }
    for (i = 4; i >= 0; i--) {
        EQ(sys_read(p[0], b, 1), 1);
        EQ(b[0], '0' + i);
    }
}

static void t_preempt(void)
{
    u32 a = sys_mmap(0, 4096, RW, N2D_MAP_SHARED | N2D_MAP_ANONYMOUS, -1, 0), t, lo = 0xffffffff, hi = 0;
    volatile u32 *n = (volatile u32 *)a;
    int pid[4], i;
    for (i = 0; i < 4; i++) {
        pid[i] = sys_fork();
        if (pid[i] == 0) for (;;) n[i]++;
    }
    t = now_ms();
    msleep(400);
    CHECK(now_ms() - t < 1500);             /* spinning processes do not starve us */
    for (i = 0; i < 4; i++) sys_kill(pid[i], N2D_SIGSTOP);
    msleep(1);
    for (i = 0; i < 4; i++) {
        lo = min_u32(lo, n[i]);
        hi = max_u32(hi, n[i]);
        sys_kill(pid[i], N2D_SIGKILL);
        EQ(sys_wait4(pid[i], NULL, 0), pid[i]);
    }
    CHECK(lo > hi / 5);                     /* roughly fair */
}

/* ---- bad pointers ---- */

static void t_bad_pointers(void)
{
    /* page 0, unmapped, kernel text, kernel data, device, wrap-around */
    static const u32 bad[] = { 8, 0x40000000, 0x80000000, 0x80100000, 0xd0000000, 0xfffffff0 };
    int p[2], f, d, z, tty, rnd;
    u32 i, ro = (u32)t_bad_pointers & ~7u;
    struct n2d_timespec ts;
    struct n2d_pollfd pf;
    EQ(sys_pipe2(p, 0), 0);
    sys_write(p[1], "data data data data", 19);
    f = sys_open("/tmp/bp", N2D_O_RDWR | N2D_O_CREAT | N2D_O_TRUNC);
    sys_write(f, "0123456789abcdef0123456789", 26);
    d = sys_open("/", 0);
    z = sys_open("/dev/zero", 0);
    rnd = sys_open("/dev/random", 0);
    tty = sys_open("/dev/console", N2D_O_RDWR);
    ts.tv_sec = 0;
    ts.tv_nsec = 1;
    pf.fd = p[0];
    pf.events = N2D_POLLIN;
    for (i = 0; i < ARRAY_LEN(bad); i++) {
        u32 b = bad[i];
        EQ(sys_open((char *)b, 0), -N2D_EFAULT);
        sys_lseek(f, 0, 0);
        EQ(SC3(SYS_read, f, b, 16), -N2D_EFAULT);
        EQ(SC3(SYS_write, f, b, 16), -N2D_EFAULT);
        EQ(SC3(SYS_read, p[0], b, 16), -N2D_EFAULT);
        EQ(SC3(SYS_write, p[1], b, 16), -N2D_EFAULT);
        EQ(SC3(SYS_read, z, b, 16), -N2D_EFAULT);
        EQ(SC3(SYS_read, rnd, b, 16), -N2D_EFAULT);
        EQ(SC3(SYS_write, tty, b, 16), -N2D_EFAULT);
        EQ(SC3(SYS_ioctl, tty, N2D_IOC_TTY_GETMODE, b), -N2D_EFAULT);
        EQ(SC3(SYS_ioctl, tty, N2D_IOC_TTY_SETMODE, b), -N2D_EFAULT);
        EQ(SC3(SYS_ioctl, tty, N2D_IOC_TTY_GETSIZE, b), -N2D_EFAULT);
        EQ(SC3(SYS_getdents64, d, b, 512), -N2D_EFAULT);
        EQ(SC2(SYS_fstat, f, b), -N2D_EFAULT);
        EQ(SC4(SYS_fstatat, N2D_AT_FDCWD, b, &ts, 0), -N2D_EFAULT);
        EQ(SC4(SYS_fstatat, N2D_AT_FDCWD, "/", b, 0), -N2D_EFAULT);
        EQ(SC3(SYS_mkdirat, N2D_AT_FDCWD, b, 0), -N2D_EFAULT);
        EQ(SC3(SYS_unlinkat, N2D_AT_FDCWD, b, 0), -N2D_EFAULT);
        EQ(SC4(SYS_renameat, N2D_AT_FDCWD, b, N2D_AT_FDCWD, "/tmp/x"), -N2D_EFAULT);
        EQ(SC4(SYS_renameat, N2D_AT_FDCWD, "/tmp/bp", N2D_AT_FDCWD, b), -N2D_EFAULT);
        EQ(SC1(SYS_chdir, b), -N2D_EFAULT);
        EQ(SC2(SYS_getcwd, b, 64), -N2D_EFAULT);
        EQ(SC2(SYS_pipe2, b, 0), -N2D_EFAULT);
        EQ(SC2(SYS_nanosleep, b, 0), -N2D_EFAULT);
        EQ(SC2(SYS_clock_gettime, 0, b), -N2D_EFAULT);
        EQ(SC3(SYS_sigaction, N2D_SIGUSR1, b, 0), -N2D_EFAULT);
        EQ(SC3(SYS_sigaction, N2D_SIGUSR1, 0, b), -N2D_EFAULT);
        EQ(SC3(SYS_sigprocmask, 0, b, 0), -N2D_EFAULT);
        EQ(SC3(SYS_sigprocmask, 0, 0, b), -N2D_EFAULT);
        EQ(SC1(SYS_uname, b), -N2D_EFAULT);
        EQ(SC3(SYS_execve, b, 0, 0), -N2D_EFAULT);
        EQ(SC3(SYS_execve, "/bin/hello", b, 0), -N2D_EFAULT);
        EQ(SC3(SYS_execve, "/bin/hello", 0, b), -N2D_EFAULT);
        EQ(SC3(SYS_getrandom, b, 16, 0), -N2D_EFAULT);
        EQ(SC3(SYS_poll, b, 1, 0), -N2D_EFAULT);
    }
    /* read-only memory as a destination */
    sys_lseek(f, 0, 0);
    EQ(SC3(SYS_read, f, ro, 16), -N2D_EFAULT);
    EQ(SC3(SYS_read, p[0], ro, 16), -N2D_EFAULT);
    EQ(SC2(SYS_fstat, f, ro), -N2D_EFAULT);
    EQ(SC2(SYS_clock_gettime, 0, ro), -N2D_EFAULT);
    EQ(SC2(SYS_pipe2, ro, 0), -N2D_EFAULT);
    /* nothing leaked: the pipe still has its data and no descriptor was lost */
    EQ(sys_read(p[0], &ts, 4), 4);
    EQ(sys_dup(0), tty + 1);
    EQ(sys_poll(&pf, 1, 0), 1);
    EQ(sys_unlink("/tmp/bp"), 0);
}

/* A buffer that is good at the start and bad at the end. */
static void t_partial_pointers(void)
{
    u8 *p = map_anon(8192);
    char *s = (char *)p + 4096 - 4;
    int f = sys_open("/tmp/pp", N2D_O_RDWR | N2D_O_CREAT | N2D_O_TRUNC);
    struct n2d_stat *st = (struct n2d_stat *)(p + 4096 - 32);
    EQ(sys_munmap((u32)p + 4096, 4096), 0);
    fill(p, 4096, 1);
    EQ(sys_write(f, p + 4000, 200), 96);
    EQ(sys_write(f, p + 4095, 200), 1);
    EQ(sys_write(f, p + 4096, 200), -N2D_EFAULT);
    sys_lseek(f, 0, 0);
    EQ(sys_read(f, p + 4090, 90), 6);
    EQ(sys_fstat(f, st), -N2D_EFAULT);
    memcpy(s, "/tmp", 4);                   /* no NUL before the end of the page */
    EQ(sys_open(s, 0), -N2D_EFAULT);
    memcpy(s, "/tm", 4);
    EQ(sys_open(s, 0), -N2D_ENOENT);
    EQ(sys_unlink("/tmp/pp"), 0);
    /* system calls may write to pages that were never touched */
    p = map_anon(8192);
    EQ(sys_stat("/", (struct n2d_stat *)(p + 4096 - 32)), 0);
    CHECK(((struct n2d_stat *)(p + 4096 - 32))->st_ino != 0);
}

/* Random system calls with random arguments, in a child. */
static void fuzz_child(void)
{
    u32 s = fault_addr, i, a[6], n, k;
    static u8 buf[8192];
    static const u32 vals[] = { 0, 1, 2, 3, 4, 7, 16, 64, 4095, 4096, 4097, 0x10000, 0x7fffffff, 0x80000000, 0x80000100,
                                0xffffffff, 0xfffff000, 0xffffff9c, 0xc0100000, 0x7ffffff0, 0x40000000 };
#define RND (s = s * 1664525 + 1013904223, s >> 7)
    /* descriptors for it to play with; nothing connected to the test's output */
    int nul = sys_open("/dev/null", N2D_O_RDWR), p[2];
    sys_dup3(nul, 0, 0);
    sys_dup3(nul, 1, 0);
    sys_dup3(nul, 2, 0);
    sys_mkdir("/tmp/fuzz");
    sys_chdir("/tmp/fuzz");
    sys_open("f1", N2D_O_CREAT | N2D_O_RDWR);
    sys_pipe2(p, N2D_O_NONBLOCK);
    memcpy(buf, "f1", 3);
    memcpy(buf + 64, "../fuzz/d", 10);
    for (i = 0; i < 400; i++) {
        n = RND % 1100;
        if (n >= 300) n = 1024 + n % 4;
        if (n == SYS_exit || n == SYS_exit_group || n == SYS_reboot || n == SYS_kill) continue;
        for (k = 0; k < 6; k++) {
            u32 r = RND % 4;
            a[k] = r == 0 ? vals[RND % ARRAY_LEN(vals)] : r == 1 ? RND % 12 : r == 2 ? (u32)buf + RND % 200 : RND;
        }
        if (n == SYS_nanosleep) a[0] = 0;
        if (n == SYS_poll) a[2] = RND % 3;
        if (n == SYS_wait4) a[2] |= 1;
        if (n == SYS_fork) {
            int pid = sys_fork();
            if (pid == 0) sys_exit(0);
            continue;
        }
        syscall6(n, a[0], a[1], a[2], a[3], a[4], a[5]);
    }
}

static void remove_tree(const char *path, int depth)
{
    u32 words[128];
    char *b = (char *)words, sub[300];
    int fd = sys_open(path, N2D_O_DIRECTORY), n;
    if (fd < 0) return;
    while ((n = sys_getdents(fd, b, sizeof words)) > 0) {
        int at;
        for (at = 0; at < n; at += ((struct n2d_dirent *)(b + at))->d_reclen) {
            struct n2d_dirent *d = (struct n2d_dirent *)(b + at);
            if (str_eq(d->d_name, ".") || str_eq(d->d_name, "..")) continue;
            snprint(sub, sizeof sub, "%s/%s", path, d->d_name);
            if (d->d_type == 4 && depth < 20) remove_tree(sub, depth + 1);
            else sys_unlink(sub);
        }
    }
    sys_close(fd);
    sys_rmdir(path);
}

static void t_fuzz(void)
{
    int rounds = full ? 1000 : 40, i, k, pid, st;
    for (i = 0; i < rounds; i++) {
        fault_addr = (u32)i * 7919 + 1;
        pid = sys_fork();
        if (pid == 0) {
            fuzz_child();
            sys_exit(0);
        }
        /* it may block on something: allow a while, then kill */
        for (k = 0; k < 200; k++) {
            int r = sys_wait4(pid, &st, N2D_WNOHANG);
            if (r == pid) break;
            EQ(r, 0);
            msleep(k < 20 ? 2 : 10);
        }
        if (k == 200) {
            sys_kill(pid, N2D_SIGKILL);
            EQ(sys_wait4(pid, &st, 0), pid);
        }
    }
    remove_tree("/tmp/fuzz", 0);
}

/* Everything at once for a while. */
static void t_mix(void)
{
    int w, i, st, rounds = full ? 100 : 10;
    for (w = 0; w < 6; w++)
        if (sys_fork() == 0) {
            char name[32];
            u32 seed = (u32)w * 77 + 1;
            on_signal(N2D_SIGCHLD, count_sig, 0);
            for (i = 0; i < rounds; i++) {
                u8 *m = map_anon(65536);
                int p[2], fd, pid, r;
                static u8 b[3000];
                fill(m, 65536, seed);
                snprint(name, sizeof name, "/tmp/mix%d", w);
                fd = sys_open(name, N2D_O_CREAT | N2D_O_TRUNC | N2D_O_RDWR);
                CHECK(fd >= 0);
                EQ(sys_pipe2(p, 0), 0);
                pid = sys_fork();
                if (pid == 0) {
                    CHECK(same(m, 65536, seed));
                    EQ(sys_write(fd, m, 65536), 65536);
                    m[5000] ^= 1;
                    EQ(sys_write(p[1], m + 5000, 3000), 3000);
                    sys_exit(0);
                }
                CHECK(pid > 0);
                sys_close(p[1]);
                for (r = 0; r < 3000;) {
                    int n = sys_read(p[0], b + r, 3000u - (u32)r);
                    if (n == -N2D_EINTR) continue;
                    CHECK(n > 0);
                    r += n;
                }
                CHECK(b[0] == (m[5000] ^ 1) && b[2999] == m[7999]);
                while ((r = sys_wait4(pid, &st, 0)) == -N2D_EINTR) {}
                EQ(r, pid);
                EQ(st, 0);
                sys_lseek(fd, 0, 0);
                memset(m, 0, 65536);
                EQ(sys_read(fd, m, 65536), 65536);
                CHECK(same(m, 65536, seed));
                sys_close(fd);
                sys_close(p[0]);
                EQ(sys_unlink(name), 0);
                EQ(sys_munmap((u32)m, 65536), 0);
                seed = seed * 31 + 7;
            }
            sys_exit(0);
        }
    for (w = 0; w < 6; w++) {
        CHECK(sys_wait4(-1, &st, 0) > 0);
        EQ(st, 0);
    }
}

/* ---- shared memory, local sockets, pseudo-terminals ---- */

static void t_shm(void)
{
    int fd = sys_shm(10000), pid, st;
    volatile u8 *a, *b;
    u32 before;

    CHECK(fd >= 0);
    a = (volatile u8 *)sys_mmap(0, 10000, RW, N2D_MAP_SHARED, fd, 0);
    b = (volatile u8 *)sys_mmap(0, 4096, N2D_PROT_READ, N2D_MAP_SHARED, fd, 4096);
    CHECK(!IS_ERR(a) && !IS_ERR(b));
    CHECK(a[0] == 0 && a[12287] == 0);
    a[4096] = 77;
    EQ(b[0], 77);
    fault_addr = (u32)b;
    EQ(in_child(do_write), N2D_SIGSEGV);
    fault_addr = (u32)sys_mmap(0, 4096, 0, N2D_MAP_SHARED, fd, 0);
    CHECK(!IS_ERR(fault_addr));
    EQ(in_child(do_read), N2D_SIGSEGV);
    EQ(sys_munmap(fault_addr, 4096), 0);
    EQ(sys_mmap(0, 16384, RW, N2D_MAP_SHARED, fd, 0), -N2D_EINVAL);
    EQ(sys_mmap(0, 4096, RW, N2D_MAP_SHARED, fd, 12288), -N2D_EINVAL);
    EQ(sys_mmap(0, 4096, RW, N2D_MAP_PRIVATE, fd, 0), -N2D_ENODEV);
    EQ(sys_read(fd, (void *)a, 1), -N2D_EINVAL);
    pid = sys_fork();                       /* shared with a child, and outlives the descriptor */
    if (pid == 0) {
        sys_close(fd);
        a[1] = 5;
        sys_exit(0);
    }
    EQ(sys_wait4(pid, &st, 0), pid);
    EQ(st, 0);
    EQ(a[1], 5);
    sys_close(fd);
    a[8192] = 9;
    EQ(sys_munmap((u32)a + 4096, 4096), 0);
    EQ(a[8192], 9);
    EQ(b[0], 77);
    EQ(sys_munmap((u32)a, 12288), 0);
    EQ(b[0], 77);
    EQ(sys_munmap((u32)b, 4096), 0);

    EQ(sys_shm(0), -N2D_EINVAL);
    EQ(sys_shm(0xffffffff), -N2D_EINVAL);
    before = kstat("pages_free");
    fd = sys_shm(4 << 20);
    CHECK(fd >= 0);
    CHECK(kstat("pages_free") + 1024 <= before);
    sys_close(fd);
    CHECK(kstat("pages_free") + 2 >= before);
    for (st = 0; (pid = sys_shm(16 << 20)) >= 0; st++) {}     /* until there is no more */
    EQ(pid, -N2D_ENOMEM);
    CHECK(st > 1);
}

static int local_to(const char *name, int op)
{
    struct n2d_sockaddr_un a;
    int fd = SC3(SYS_socket, N2D_AF_LOCAL, N2D_SOCK_STREAM, 0), r;
    CHECK(fd >= 0);
    memset(&a, 0, sizeof a);
    a.sun_family = N2D_AF_LOCAL;
    memcpy(a.sun_path, name, str_len(name));
    r = SC3(op, fd, &a, sizeof a);
    if (r < 0) {
        sys_close(fd);
        return r;
    }
    return fd;
}

static u32 ready(int fd)
{
    struct n2d_pollfd p;
    p.fd = fd;
    p.events = N2D_POLLIN | N2D_POLLOUT;
    CHECK(sys_poll(&p, 1, 0) >= 0);
    return (u32)p.revents;
}

static void t_local(void)
{
    static u8 b[40000];
    int l, c, s, n, i, p[2], pid, st;

    EQ(local_to("test", SYS_connect), -N2D_ECONNREFUSED);
    l = local_to("test", SYS_bind);
    EQ(SC2(SYS_listen, l, 1), 0);
    EQ(ready(l), 0);
    n = local_to("test", SYS_bind);
    EQ(SC2(SYS_listen, n, 1), -N2D_EADDRINUSE);
    sys_close(n);
    c = local_to("test", SYS_connect);
    CHECK(c >= 0);
    EQ(local_to("test", SYS_connect), -N2D_ECONNREFUSED);     /* backlog of one */
    EQ(ready(l), N2D_POLLIN);
    EQ(sys_write(c, "early", 5), 5);
    s = SC3(SYS_accept, l, 0, 0);
    CHECK(s >= 0);
    EQ(ready(s), N2D_POLLIN | N2D_POLLOUT);
    EQ(SC6(SYS_recvfrom, s, b, sizeof b, 0, 0, 0), 5);
    CHECK(!memcmp(b, "early", 5));
    EQ(ready(s), N2D_POLLOUT);
    sys_fcntl(s, N2D_F_SETFL, N2D_O_NONBLOCK);
    EQ(sys_read(s, b, 1), -N2D_EAGAIN);
    for (n = 0; (i = sys_write(s, b, 1000)) > 0;) n += i;
    EQ(i, -N2D_EAGAIN);
    EQ(n, 16384);
    CHECK(!(ready(s) & N2D_POLLOUT));
    while (n > 0) {
        i = sys_read(c, b, sizeof b);
        CHECK(i > 0);
        n -= i;
    }
    sys_fcntl(s, N2D_F_SETFL, 0);

    /* more than the buffer holds, both ends blocking */
    pid = sys_fork();
    if (pid == 0) {
        fill(b, sizeof b, 3);
        EQ(sys_write(c, b, sizeof b), sizeof b);
        sys_exit(0);
    }
    for (n = 0; n < (int)sizeof b; n += i) {
        i = sys_read(s, b + n, sizeof b - (u32)n);
        CHECK(i > 0);
    }
    CHECK(same(b, sizeof b, 3));
    EQ(sys_wait4(pid, &st, 0), pid);
    EQ(st, 0);

    /* descriptors */
    EQ(sys_ioctl(s, N2D_IOC_RECVFD, 0), -N2D_EAGAIN);
    EQ(sys_ioctl(c, N2D_IOC_SENDFD, 99), -N2D_EBADF);
    EQ(sys_ioctl(c, N2D_IOC_SENDFD, (u32)l), -N2D_EINVAL);
    EQ(sys_pipe2(p, 0), 0);
    EQ(sys_ioctl(c, N2D_IOC_SENDFD, (u32)p[1]), 0);
    sys_close(p[1]);
    n = sys_ioctl(s, N2D_IOC_RECVFD, 0);
    CHECK(n >= 0);
    EQ(sys_write(n, "x", 1), 1);
    sys_close(n);
    EQ(sys_read(p[0], b, 9), 1);
    EQ(sys_read(p[0], b, 9), 0);            /* the last writer is gone */
    n = sys_open("/dev/null", 0);
    for (i = 0; sys_ioctl(c, N2D_IOC_SENDFD, (u32)n) == 0; i++) {}
    EQ(i, 8);                               /* never received: must not leak */

    EQ(sys_write(c, "bye", 3), 3);
    sys_close(c);
    EQ(ready(s), N2D_POLLIN | N2D_POLLHUP);
    EQ(sys_read(s, b, 9), 3);
    EQ(sys_read(s, b, 9), 0);
    on_signal(N2D_SIGPIPE, count_sig, 0);
    EQ(sys_write(s, b, 1), -N2D_EPIPE);
    c = local_to("test", SYS_connect);      /* closed before anybody accepts */
    CHECK(c >= 0);
    sys_close(l);
    EQ(sys_read(c, b, 1), 0);
    EQ(local_to("test", SYS_connect), -N2D_ECONNREFUSED);
}

static void t_pty(void)
{
    static const u32 size[2] = { 100, 30 }, other[2] = { 40, 10 };
    char b[64];
    u32 got[2], mode = N2D_TTY_RAW | N2D_TTY_NOECHO;
    int p[2], pid, st, n, sync[2];

    EQ(sys_openpty(p, size), 0);
    EQ(sys_write(p[0], "ab\177c\n", 5), 5);
    EQ(sys_read(p[1], b, sizeof b), 3);
    CHECK(!memcmp(b, "ac\n", 3));
    n = sys_read(p[0], b, sizeof b);        /* the echo */
    EQ(n, 8);
    CHECK(!memcmp(b, "ab\b \bc\r\n", 8));
    EQ(sys_write(p[1], "one\ntwo", 7), 7);
    EQ(sys_read(p[0], b, sizeof b), 8);
    CHECK(!memcmp(b, "one\r\ntwo", 8));
    EQ(sys_ioctl(p[1], N2D_IOC_TTY_GETSIZE, (u32)got), 0);
    CHECK(got[0] == 100 && got[1] == 30);

    /* ^C and a new size reach the processes of this terminal only */
    hits = 0;
    on_signal(N2D_SIGINT, count_sig, 0);
    on_signal(N2D_SIGWINCH, count_sig, 0);
    EQ(sys_pipe2(sync, 0), 0);
    pid = sys_fork();
    if (pid == 0) {
        int fd;
        EQ(sys_ioctl(p[1], N2D_IOC_TTY_CONTROL, 1), 0);
        fd = sys_open("/dev/tty", N2D_O_RDWR);
        CHECK(fd >= 0);
        sys_close(p[0]);
        EQ(sys_write(fd, "hi", 2), 2);
        EQ(sys_read(fd, b, 1), -N2D_EINTR);
        EQ(hits, 1);
        EQ(sys_write(sync[1], "1", 1), 1);
        EQ(sys_read(fd, b, 1), -N2D_EINTR);
        EQ(hits, 2);
        EQ(sys_ioctl(fd, N2D_IOC_TTY_GETSIZE, (u32)got), 0);
        EQ(got[0], 40);
        on_signal(N2D_SIGHUP, count_sig, 0);
        EQ(sys_write(sync[1], "2", 1), 1);
        n = sys_read(fd, b, 1);             /* the master goes away */
        CHECK(n == -N2D_EINTR || n == 0);
        EQ(hits, 3);
        EQ(sys_read(fd, b, 1), 0);
        EQ(sys_write(fd, "x", 1), -N2D_EIO);
        EQ(sys_ioctl(fd, N2D_IOC_TTY_CONTROL, 1), -N2D_EIO);
        EQ(sys_open("/dev/tty", N2D_O_RDWR), -N2D_ENXIO);
        sys_exit(0);
    }
    sys_close(p[1]);
    EQ(sys_read(p[0], b, 2), 2);
    msleep(20);
    EQ(sys_write(p[0], "\003", 1), 1);
    EQ(sys_read(sync[0], b, 1), 1);
    msleep(20);
    EQ(sys_ioctl(p[0], N2D_IOC_TTY_SETSIZE, (u32)other), 0);
    EQ(sys_read(sync[0], b, 1), 1);
    EQ(hits, 0);
    msleep(20);
    sys_close(p[0]);
    EQ(sys_wait4(pid, &st, 0), pid);
    EQ(st, 0);

    /* the terminal side goes away: what it wrote, then end of file */
    EQ(sys_openpty(p, NULL), 0);
    EQ(sys_ioctl(p[1], N2D_IOC_TTY_SETMODE, (u32)&mode), 0);
    EQ(sys_write(p[0], "\003\r", 2), 2);
    EQ(sys_read(p[1], b, sizeof b), 2);
    CHECK(b[0] == 3 && b[1] == '\r');
    EQ(ready(p[0]), N2D_POLLOUT);
    EQ(sys_write(p[1], "end", 3), 3);
    sys_close(p[1]);
    CHECK(ready(p[0]) & N2D_POLLHUP);
    EQ(sys_read(p[0], b, sizeof b), 3);
    EQ(sys_read(p[0], b, sizeof b), 0);
    sys_close(p[0]);

    /* flow control in both directions */
    EQ(sys_openpty(p, NULL), 0);
    sys_ioctl(p[1], N2D_IOC_TTY_SETMODE, (u32)&mode);
    sys_fcntl(p[0], N2D_F_SETFL, N2D_O_NONBLOCK);
    sys_fcntl(p[1], N2D_F_SETFL, N2D_O_NONBLOCK);
    memset(b, 'z', sizeof b);
    for (st = 0; (n = sys_write(p[0], b, sizeof b)) > 0;) st += n;
    EQ(n, -N2D_EAGAIN);
    CHECK(st > 2000 && !(ready(p[0]) & N2D_POLLOUT));
    while (st > 0) {
        n = sys_read(p[1], b, sizeof b);
        CHECK(n > 0);
        st -= n;
    }
    for (st = 0; (n = sys_write(p[1], b, sizeof b)) > 0;) st += n;
    EQ(n, -N2D_EAGAIN);
    while (st > 0) {
        n = sys_read(p[0], b, sizeof b);
        CHECK(n > 0);
        st -= n;
    }
    EQ(sys_read(p[0], b, 1), -N2D_EAGAIN);
}

/* Writers waiting for room must sleep. With two of them on one buffer, or one in
 * each direction of a connection, each used to wake the other before sleeping
 * again: for ever, inside the kernel, where no interrupt gets in. */
static u32 state_of(int pid, u64 *cpu)
{
    struct n2d_procinfo p;
    int i;
    for (i = 0; SC2(SYS_procinfo, i, &p) == 0; i++)
        if (p.pid == pid) {
            *cpu = p.ticks;
            return p.state;
        }
    fail(__LINE__, "no such process", pid);
    return 0;
}

static void wait_asleep(int pid)
{
    u32 t = now_ms();
    u64 cpu;
    while (state_of(pid, &cpu) != N2D_PS_SLEEPING) {
        CHECK(now_ms() - t < 3000);
        msleep(1);
    }
}

static void both_asleep(int a, int b)
{
    u32 t = now_ms(), hz = kstat("hz");
    u64 a0, b0, a1, b1;
    while (state_of(a, &a0) != N2D_PS_SLEEPING || state_of(b, &b0) != N2D_PS_SLEEPING) {
        CHECK(now_ms() - t < 3000);
        msleep(1);
    }
    msleep(50);
    EQ(state_of(a, &a1), N2D_PS_SLEEPING);
    EQ(state_of(b, &b1), N2D_PS_SLEEPING);
    CHECK((a1 - a0) + (b1 - b0) < hz / 200);    /* 5 ms of the 50 would be far too much */
}

static void drain(int fd, u32 n)
{
    static u8 b[4096];
    while (n) {
        int r = sys_read(fd, b, min_u32(n, sizeof b));
        CHECK(r > 0);
        n -= (u32)r;
    }
}

static void both_done(int a, int b)
{
    int st = -1;
    EQ(sys_wait4(a, &st, 0), a);
    EQ(st, 0);
    EQ(sys_wait4(b, &st, 0), b);
    EQ(st, 0);
}

static void t_writers_sleep(void)
{
    static u8 b[40000];
    int p[2], a, c, l, s, w;

    /* a pipe: the second writer finds room, and the first one waiting for it */
    EQ(sys_pipe2(p, 0), 0);
    a = sys_fork();
    if (a == 0) {
        EQ(sys_write(p[1], b, 20000), 20000);
        sys_exit(0);
    }
    wait_asleep(a);
    w = sys_fork();
    if (w == 0) {
        EQ(sys_read(p[0], b, 8000), 8000);
        EQ(sys_write(p[1], b, 20000), 20000);
        sys_exit(0);
    }
    both_asleep(a, w);
    drain(p[0], 32000);
    both_done(a, w);
    sys_close(p[0]);
    sys_close(p[1]);

    /* a local connection: both sides write more than the other side's buffer holds */
    l = local_to("writers", SYS_bind);
    EQ(SC2(SYS_listen, l, 1), 0);
    c = local_to("writers", SYS_connect);
    s = SC3(SYS_accept, l, 0, 0);
    CHECK(c >= 0 && s >= 0);
    a = sys_fork();
    if (a == 0) {
        EQ(sys_write(c, b, sizeof b), sizeof b);
        sys_exit(0);
    }
    w = sys_fork();
    if (w == 0) {
        EQ(sys_write(s, b, sizeof b), sizeof b);
        sys_exit(0);
    }
    both_asleep(a, w);
    drain(s, sizeof b);
    drain(c, sizeof b);
    both_done(a, w);
    sys_close(l);
    sys_close(c);
    sys_close(s);

    /* a terminal that nobody shows: two programs print to it */
    EQ(sys_openpty(p, NULL), 0);
    a = sys_fork();
    if (a == 0) {
        EQ(sys_write(p[1], b, 9000), 9000);
        sys_exit(0);
    }
    w = sys_fork();
    if (w == 0) {
        EQ(sys_write(p[1], b, 9000), 9000);
        sys_exit(0);
    }
    both_asleep(a, w);
    drain(p[0], 18000);
    both_done(a, w);
}

/* ---- runner ---- */

struct test { const char *name; void (*fn)(void); };
#define T(n) { #n, t_##n }
static const struct test tests[] = {
    T(ids), T(uname), T(unknown_syscall), T(sockets_absent), T(syscall_regs),
    T(bss_data), T(brk), T(faults), T(misaligned), T(mmap), T(mmap_file), T(mmap_shared),
    T(stack_growth), T(cow), T(cow_parent_first), T(cow_kernel_write), T(overcommit),
    T(commit_readonly), T(commit_pipes), T(commit_files), T(commit_links), T(commit_far), T(commit_rename), T(commit_holes),
    T(commit_datagrams), T(commit_tables), T(prot_none), T(stop_blocked), T(long_calls),
    T(exit_status), T(wait), T(orphan), T(fork_storm), T(fork_exit_loop),
    T(exec_args), T(exec_errors), T(exec_mutated), T(shebang), T(exec_fds), T(exec_storm),
    T(file_io), T(big_file), T(open_errors), T(dirs), T(getdents), T(unlink_open), T(rename), T(link), T(attr), T(statfs), T(procinfo), T(fds), T(dev),
    T(disk), T(fb), T(audio), T(mnt), T(hostile),
    T(pipe), T(pipe_big), T(pipe_atomic), T(nonblock), T(poll),
    T(signal), T(signal_mask), T(signal_stack), T(kill_child), T(eintr), T(signal_regs), T(signal_fault), T(stop_cont), T(sigchld),
    T(shm), T(local), T(pty), T(writers_sleep),
    T(time), T(sleep_order), T(preempt),
    T(bad_pointers), T(partial_pointers), T(fuzz), T(mix)
};

int main(int argc, char **argv, char **envp);
int main(int argc, char **argv, char **envp)
{
    u32 i, failed = 0, number = 0, before, after, tries, procs;
    const char *mode = argc > 1 ? argv[1] : "quick";

    if (str_eq(mode, "--args")) return child_args(argc, argv, envp);
    if (str_eq(mode, "--shebang")) return child_shebang(argc, argv);
    if (str_eq(mode, "--fds")) return child_fds(argv);
    full = str_eq(mode, "full");
    n2d = (int)kstat("n2d");
    dprint(1, "TAP version 13\n");
    before = kstat("pages_free");
    procs = kstat("procs");
    for (i = 0; i < ARRAY_LEN(tests); i++) {
        int st, pid;
        u32 t = now_ms();
        if (!full && !str_eq(mode, "quick") && !str_eq(mode, tests[i].name)) continue;
        pid = sys_fork();
        if (pid == 0) {
            tests[i].fn();
            sys_exit(0);
        }
        st = 0;
        if (pid < 0 || sys_wait4(pid, &st, 0) != pid) st = -1;
        number++;
        if (st) failed++;
        if (st) dprint(1, "not ok %u - %s # status %x\n", number, tests[i].name, st);
        else dprint(1, "ok %u - %s # %u ms\n", number, tests[i].name, now_ms() - t);
    }
    /* Everything the tests used must have been given back. A few pages may
     * stay in partly used slabs; orphans need a moment to be reaped. */
    for (tries = 0; tries < 100; tries++) {
        after = kstat("pages_free");
        if (after + 8 >= before && kstat("procs") == procs) break;
        msleep(10);
    }
    number++;
    if (after + 8 < before || kstat("procs") != procs) {
        failed++;
        dprint(1, "not ok %u - no_leaks # free pages %u -> %u, %u processes\n", number, before, after, kstat("procs"));
    } else {
        dprint(1, "ok %u - no_leaks # free pages %u -> %u\n", number, before, after);
    }
    dprint(1, "1..%u\n# %u failed\n", number, failed);
    return failed != 0;
}
