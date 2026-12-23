/* Kernel fuzzer: processes that make random system calls with mostly plausible
 * arguments. The kernel must survive, stay responsive and lose no memory; what
 * the calls return does not matter.
 *   fuzz SEED ROUNDS [DIR [stats]]     prints TAP; the same seed gives the same calls
 * Each round starts a few processes sharing descriptors, a scratch directory
 * (DIR, default /tmp) and memory, and kills what is left after a while. */
#include "mini.h"

void enter_with_sp(u32 sp, u32 number);     /* kasm.S: a system call on any stack */
int catch_frame(u32 *frame);                /* kasm.S: sigreturn to a frame */

#define PROCS 4
#define CALLS 600
#define NPIDS 32

struct shared {
    volatile int pid[NPIDS];                /* who may be sent signals */
    volatile u32 calls;
    volatile u16 done[1100], good[1100];    /* per system call, for "fuzz ... stats" */
};
static struct shared *sh;                   /* anybody may scribble on it */
static int boss;                            /* the supervisor: older processes are not ours */
static u32 seed;
static u8 data[3 * 4096 + 64];
static u32 areas[8], nareas;
static const char *home;                    /* the scratch directory */

static u32 rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}
static u32 below(u32 n) { return (rnd() >> 4) % n; }
static int one_in(u32 n) { return below(n) == 0; }

/* ---- arguments ---- */

static u32 any_word(void)
{
    static const u32 v[] = {
        0, 1, 2, 3, 4, 7, 8, 12, 16, 31, 32, 33, 127, 128, 255, 256, 1023, 1024, 4095, 4096, 4097, 8192, 16384,
        65535, 65536, 0x7fff, 0x8000, 0x3fffffff, 0x40000000, 0x7fffefff, 0x7ffff000, 0x7ffffff0, 0x7fffffff,
        0x80000000, 0x80000001, 0x80001000, 0x80100000, 0xc0100000, 0xcc000000, 0xd0000000, 0xe0000000, 0xf0004000,
        0xffffff9c, 0xfffff000, 0xfffffffc, 0xffffffff
    };
    u32 k = below(8);
    if (k < 5) return v[below(ARRAY_LEN(v))];
    if (k < 7) return below(300);
    return rnd();
}

/* A pointer: usually to our buffer, near the end of a page, or somewhere else. */
static u32 pointer(void)
{
    u32 k = below(16);
    if (k < 8) return (u32)data + below(2048) * 4;
    if (k < 10) return (u32)data + below(8192);
    if (k < 12 && nareas) return areas[below(nareas)] + (one_in(2) ? below(4096) : 4096 - below(64));
    if (k == 12) return (u32)data | 4095;
    if (k == 13) return (u32)rnd & ~3u;     /* text: read-only */
    if (k == 14) return 0x80000000u + below(0x100000) * 4;      /* the kernel, its data included */
    return any_word();
}

static u32 size(void)
{
    u32 k = below(8);
    if (k < 3) return below(64);
    if (k < 6) return below(9000);
    return any_word();
}

/* Descriptors by what they were opened as; they may have become something else. */
enum { DIR, FILE, SOCK, ANY };
static u32 fds[3][8];

static u32 desc(int kind)
{
    if (one_in(24)) return any_word();
    if (one_in(6)) return below(24);
    return fds[kind == ANY ? below(3) : (u32)kind][below(8)];
}

/* Would this path, somewhere in our buffer, lead out of the scratch directory? */
static int leads_out(const u8 *q)
{
    const u8 *end = data + sizeof data;
    if (*q == '/') return 1;
    for (; q + 1 < end && *q; q++)
        if (q[0] == '.' && q[1] == '.') return 1;
    return 0;
}

/* Nothing outside the scratch directory may change: other tests come after us.
 * Names that lead there are only for calls that just look. */
static u32 path(int look)
{
    static const char *const names[] = {
        "a", "b", "c", "d", "d/a", "d/b", "d/c", "d/d", "d/d/a", "d/d/d", "e", "e/a", "e/d", ".", "", "./a", "d/",
        "d/..", "d/../e", "a/", "a/b", "d/.", "/nope/x", "//", "/", "..", "/dev", "/etc", "/dev/null", "/dev/zero",
        "/dev/random", "/dev/console", "/dev/fb0", "/dev/input", "/dev/audio", "/dev/net", "/bin/hello", "/bin/script"
    };
    static char odd[1200];
    if (one_in(16)) {
        u32 q = one_in(2) ? any_word() : (u32)data + below(sizeof data);
        if (look || q < (u32)data || q >= (u32)data + sizeof data || !leads_out((const u8 *)q)) return q;
    }
    if (one_in(24)) {
        u32 n = below(5) ? 250 + below(10) : 1015 + below(20);
        memset(odd, 'n', n);
        odd[n] = 0;
        return (u32)odd;
    }
    return (u32)names[!one_in(3) ? below(13) : below(look ? ARRAY_LEN(names) : 23)];
}

static u32 dirfd(void) { return one_in(4) ? desc(DIR) : (u32)N2D_AT_FDCWD; }

static u32 victim(void) { return (u32)sh->pid[below(NPIDS)]; }

static void put(u32 at, u32 v) { ((u32 *)(void *)data)[at] = v; }

/* A structure at the start of data, filled with what a call wants to see there. */
static u32 filled(int what)
{
    u32 i;
    switch (what) {
    case SYS_nanosleep:
        put(0, 0);
        put(1, one_in(8) ? any_word() : 0);
        put(2, one_in(8) ? any_word() : below(2000000));
        break;
    case SYS_poll:
        for (i = 0; i < 32; i += 2) {
            put(i, desc(ANY));
            put(i + 1, below(64));
        }
        break;
    case SYS_connect:
        put(0, 2 | below(4) << 24 | 4u << 16);          /* ports 0x400 .. 0x403 */
        put(1, one_in(12) ? any_word() : 0x0100007f);
        put(2, 0);
        put(3, 0);
        break;
    default:
        for (i = 0; i < 8; i++) put(i, any_word());
    }
    return one_in(12) ? pointer() : (u32)data;
}

/* ---- signals ---- */

static volatile int nested, faults;
static void handler(int sig)
{
    /* returning to a faulting instruction for ever is legal, but dull */
    if ((sig == N2D_SIGSEGV || sig == N2D_SIGBUS || sig == N2D_SIGILL || sig == N2D_SIGTRAP) && ++faults > 3) sys_exit(1);
    if (++nested < 4 && one_in(4)) SC2(SYS_kill, SC0(SYS_getpid), 1 + (u32)sig % 31);
    nested--;
}

static u32 action(void)
{
    static struct n2d_sigaction a;
    u32 k = below(8);
    a.handler = k < 5 ? handler : (void (*)(int))(k == 5 ? N2D_SIG_IGN : k == 6 ? N2D_SIG_DFL : any_word());
    a.mask = one_in(2) ? 0 : rnd();
    a.flags = one_in(16);
    a.restorer = one_in(16) ? (void (*)(void))any_word() : sig_restorer;
    return one_in(12) ? pointer() : (u32)&a;
}

/* Forged frames: user registers may become anything, nothing else may change. */
static void forge(void)
{
    static u32 f[36];
    u32 i;
    for (i = 1; i < 36; i++) f[i] = any_word();
    if (one_in(2)) SC2(SYS_kill, SC0(SYS_getpid), below(32));
    f[0] = one_in(8) ? rnd() : 0x4e324453;
    if (one_in(2)) catch_frame(f);
    enter_with_sp(one_in(2) ? (u32)f : any_word(), SYS_sigreturn);
}

/* ---- programs ---- */

/* A copy of a real program with a few header bytes changed, then run. */
static void bad_program(void)
{
    static u8 img[24576];
    static const u8 at[] = { 0, 4, 16, 18, 24, 25, 27, 28, 29, 31, 42, 44, 45 };
    char *av[3];
    int fd = sys_open("/bin/hello", 0), n = sys_read(fd, img, sizeof img);
    u32 i, k;
    if (fd >= 0) sys_close(fd);
    if (n < 200) return;
    for (i = 1 + below(3); i > 0; i--) {
        k = one_in(4) ? at[below(ARRAY_LEN(at))] : 52 + below(96);
        if (one_in(2)) *(u32 *)(void *)(img + (k & ~3u)) = any_word();
        else img[k] = (u8)rnd();
    }
    fd = SC4(SYS_openat, N2D_AT_FDCWD, "prog", N2D_O_CREAT | N2D_O_TRUNC | N2D_O_WRONLY, 0755);
    if (fd < 0) return;
    sys_write(fd, img, (u32)n);
    sys_close(fd);
    av[0] = "prog";
    av[1] = av[2] = NULL;
    sys_execve("prog", av, NULL);
}

static void script(void)
{
    static const char *const text[] = { "#!", "#!prog\n", "#! /bin/hello x \n", "#!s\n", "#!/bin/echo a b c", "#!\t \t", "#!d\n" };
    const char *t = text[below(ARRAY_LEN(text))];
    char *av[4];
    int fd = SC4(SYS_openat, N2D_AT_FDCWD, "s", N2D_O_CREAT | N2D_O_TRUNC | N2D_O_WRONLY, 0755);
    if (fd < 0) return;
    sys_write(fd, t, str_len(t));
    sys_close(fd);
    av[0] = one_in(3) ? NULL : "s";
    av[1] = one_in(4) ? (char *)pointer() : "x";
    av[2] = av[3] = NULL;
    sys_execve("s", av, one_in(4) ? (char **)pointer() : av);
}

/* ---- one call ---- */

static void remember_fd(int kind, int fd)
{
    if (fd >= 0) fds[kind][below(8)] = (u32)fd;
}

/* A local address: one of a few names */
static u32 local_name(void)
{
    u32 i;
    for (i = 1; i < 8; i++) put(i, 0);
    put(0, N2D_AF_LOCAL | ('a' + below(3)) << 16);
    return (u32)data;
}

/* State that random calls would seldom build: some open files, connections. */
static void set_up(void)
{
    char name[4];
    int l, c;
    /* the supervisor wakes us up with these */
    put(0, 0);
    SC3(SYS_sigprocmask, N2D_SIG_SETMASK, data, 0);
    on_signal(N2D_SIGALRM, handler, 0);
    on_signal(N2D_SIGINT, handler, 0);
    sys_chdir(home);
    name[0] = (char)('a' + below(3));
    name[1] = 0;
    remember_fd(FILE, sys_open(name, N2D_O_RDWR | N2D_O_CREAT));
    sys_mkdir("d");
    remember_fd(DIR, sys_open(one_in(2) ? "d" : ".", 0));
    remember_fd(FILE, sys_open(one_in(2) ? "/dev/fb0" : "/dev/net", N2D_O_RDWR | N2D_O_NONBLOCK));
    l = SC3(SYS_socket, N2D_AF_INET, N2D_SOCK_STREAM, 0);
    c = SC3(SYS_socket, N2D_AF_INET, N2D_SOCK_STREAM, 0);
    remember_fd(SOCK, l);
    remember_fd(SOCK, c);
    SC3(SYS_fcntl, l, N2D_F_SETFL, N2D_O_NONBLOCK);
    SC3(SYS_fcntl, c, N2D_F_SETFL, N2D_O_NONBLOCK);
    put(0, 2 | below(4) << 24 | 4u << 16);
    put(1, 0x0100007f);
    SC3(SYS_bind, l, data, 16);
    SC3(SYS_listen, l, 1 + below(3), 0);
    SC3(SYS_connect, c, data, 16);
    msleep(1);
    remember_fd(SOCK, SC3(SYS_accept, l, 0, 0));
    l = SC3(SYS_socket, N2D_AF_LOCAL, N2D_SOCK_STREAM, 0);
    c = SC3(SYS_socket, N2D_AF_LOCAL, N2D_SOCK_STREAM, 0);
    remember_fd(SOCK, l);
    remember_fd(SOCK, c);
    SC3(SYS_fcntl, l, N2D_F_SETFL, N2D_O_NONBLOCK);
    if (one_in(2)) SC3(SYS_fcntl, c, N2D_F_SETFL, N2D_O_NONBLOCK);
    SC3(SYS_bind, l, local_name(), 32);
    SC3(SYS_listen, l, 1 + below(3), 0);
    SC3(SYS_connect, c, data, 32);
    remember_fd(SOCK, SC3(SYS_accept, l, 0, 0));
    remember_fd(FILE, SC1(SYS_shm_create, 1 + below(40000)));
    if (SC2(SYS_openpty, data, 0) == 0) {
        remember_fd(FILE, (int)((u32 *)(void *)data)[0]);
        remember_fd(FILE, (int)((u32 *)(void *)data)[1]);
    }
}

static void remember(u32 p)
{
    if (!IS_ERR(p)) areas[nareas < ARRAY_LEN(areas) ? nareas++ : below(ARRAY_LEN(areas))] = p;
}

static void add_pid(int pid) { sh->pid[below(NPIDS)] = pid; }

static void one_call(int depth)
{
    static const u16 plain[] = {
        SYS_getcwd, SYS_dup, SYS_dup3, SYS_fcntl, SYS_ioctl, SYS_mkdirat, SYS_unlinkat, SYS_renameat, SYS_ftruncate,
        SYS_chdir, SYS_openat, SYS_close, SYS_pipe2, SYS_getdents64, SYS_lseek, SYS_read, SYS_write, SYS_fstatat,
        SYS_fstat, SYS_fsync, SYS_nanosleep, SYS_clock_gettime, SYS_kill, SYS_sigaction, SYS_sigprocmask, SYS_uname,
        SYS_getpid, SYS_getppid, SYS_socket, SYS_bind, SYS_listen, SYS_accept, SYS_connect, SYS_getsockname,
        SYS_getpeername, SYS_sendto, SYS_recvfrom, SYS_setsockopt, SYS_getsockopt, SYS_shutdown, SYS_brk, SYS_munmap,
        SYS_mmap, SYS_wait4, SYS_getrandom, SYS_fork, SYS_poll, SYS_sync, SYS_reboot,
        SYS_shm_create, SYS_openpty,
        /* more of what builds state */
        SYS_openat, SYS_openat, SYS_openat, SYS_read, SYS_write, SYS_read, SYS_write, SYS_mkdirat, SYS_renameat,
        SYS_pipe2, SYS_socket, SYS_mmap, SYS_mmap, SYS_fork, SYS_connect, SYS_listen
    };
    static const u32 ioctls[] = {
        N2D_IOC_TTY_GETMODE, N2D_IOC_TTY_GETSIZE, N2D_IOC_FB_GETMODE, N2D_IOC_FB_SETMODE, N2D_IOC_FB_PRESENT,
        N2D_IOC_AUDIO_SETRATE, N2D_IOC_AUDIO_LEVEL, N2D_IOC_TTY_SETMODE, N2D_IOC_TTY_SETSIZE, N2D_IOC_TTY_CONTROL,
        N2D_IOC_SENDFD, N2D_IOC_RECVFD
    };
    static const char *const devices[] = { "/dev/null", "/dev/zero", "/dev/random", "/dev/console", "/dev/fb0",
                                           "/dev/input", "/dev/audio", "/dev/net", "/bin/hello", "/bin/script" };
    static const char *const asks[] = { "ping 127.0.0.1", "ping", "resolve localhost", "resolve", "resolve a.b", "wait",
                                        "static 10.0.0.2 255.0.0.0 0.0.0.0 1.2.3.4", "static", "static 1", "x", "" };
    u32 n = plain[below(ARRAY_LEN(plain))], a, b, c, d, e, f;
    int r;

    if (one_in(60)) set_up();
    if (one_in(500)) forge();
    if (depth && one_in(60)) bad_program();
    if (depth && one_in(60)) script();
    if (one_in(1000)) enter_with_sp(any_word(), SYS_getpid);
    if (one_in(1500)) *(volatile u32 *)any_word() = 1;
    if (one_in(60)) {
        const char *q = asks[below(ARRAY_LEN(asks))];
        sys_write((int)desc(FILE), q, str_len(q));
    }
    if (one_in(30)) {                       /* no plausibility at all */
        n = one_in(2) ? n : below(1200);
        if (n == SYS_reboot || n == SYS_kill || n == SYS_exit || n == SYS_exit_group || n == SYS_nanosleep) return;
        a = any_word(); b = any_word(); c = any_word(); d = any_word(); e = any_word(); f = any_word();
        if (n == SYS_fork) return;
        syscall6(n, a, b, c, d, e, f);
        return;
    }
    a = desc(n >= SYS_socket && n <= SYS_shutdown ? SOCK : n == SYS_getdents64 || n == SYS_chdir ? DIR : one_in(4) ? ANY : FILE);
    b = pointer(); c = size(); d = any_word(); e = any_word(); f = any_word();
    switch (n) {
    case SYS_getcwd: case SYS_getrandom: a = b; b = min_u32(c, 1 << 20); c = one_in(8); break;
    case SYS_dup3: b = desc(ANY); c = one_in(4) ? any_word() : one_in(2) ? N2D_O_CLOEXEC : 0; break;
    case SYS_fcntl: b = below(6); c = one_in(2) ? N2D_O_NONBLOCK : any_word(); break;
    case SYS_ioctl:
        c = one_in(3) ? filled(n) : b;
        b = ioctls[below(ARRAY_LEN(ioctls))];
        if (b == N2D_IOC_SENDFD || b == N2D_IOC_RECVFD) {
            a = desc(SOCK);
            c = desc(ANY);
        } else if (b == N2D_IOC_TTY_CONTROL) c = below(2);
        else if (b == N2D_IOC_TTY_SETMODE && one_in(2)) put(0, below(4)), c = (u32)data;
        break;
    case SYS_shm_create: a = one_in(4) ? any_word() : 1 + below(100000); break;
    case SYS_openpty: a = b; b = one_in(2) ? 0 : pointer(); break;
    case SYS_mkdirat: a = dirfd(); b = path(0); break;
    case SYS_unlinkat: a = dirfd(); b = path(0); c = one_in(2) ? N2D_AT_REMOVEDIR : 0; break;
    case SYS_renameat: a = dirfd(); b = path(0); c = dirfd(); d = path(0); break;
    case SYS_ftruncate: b = one_in(2) ? below(30000) : any_word(); break;
    case SYS_chdir:
        if (!one_in(4)) return;             /* mostly stay in the scratch directory */
        a = path(0);
        break;
    case SYS_openat:
        a = dirfd(); b = path(0);
        c = below(3) | (one_in(2) ? N2D_O_CREAT : 0) | (one_in(6) ? N2D_O_TRUNC : 0) | (one_in(6) ? N2D_O_APPEND : 0) |
            (one_in(2) ? N2D_O_NONBLOCK : 0) | (one_in(8) ? N2D_O_EXCL : 0) | (one_in(4) ? N2D_O_DIRECTORY : 0) |
            (one_in(40) ? rnd() : 0);
        d = 0755;
        if (one_in(8)) {                    /* a device, or a file outside that must stay as it is */
            b = (u32)devices[below(ARRAY_LEN(devices))];
            c &= ~(N2D_O_CREAT | N2D_O_TRUNC | (*(const char *)(b + 1) == 'b' ? 3u : 0));
        }
        if (c & N2D_O_DIRECTORY) c &= ~(3u | N2D_O_CREAT | N2D_O_TRUNC);
        break;
    case SYS_close: if (!one_in(3)) return; break;
    case SYS_pipe2: a = b; b = one_in(2) ? N2D_O_NONBLOCK : one_in(8) ? any_word() : 0; break;
    case SYS_lseek: b = one_in(2) ? below(20000) : any_word(); c = below(4); break;
    case SYS_fstatat: a = dirfd(); c = b; b = path(1); d = one_in(8); break;
    case SYS_nanosleep: a = filled(n); break;
    case SYS_clock_gettime: a = below(3); break;
    case SYS_kill:
        a = victim();
        b = below(33);
        if ((int)a <= boss) return;
        if (b == N2D_SIGSTOP || b == N2D_SIGTSTP) SC2(SYS_kill, victim(), N2D_SIGCONT);
        break;
    case SYS_sigaction: a = one_in(16) ? any_word() : 1 + below(31); b = one_in(8) ? 0 : action(); c = one_in(2) ? 0 : pointer(); break;
    case SYS_sigprocmask: a = below(4); b = filled(n); if (!one_in(4)) put(0, 1u << below(32)); c = one_in(2) ? 0 : pointer(); break;
    case SYS_uname: a = b; break;
    case SYS_socket: a = one_in(16) ? any_word() : one_in(3) ? N2D_AF_LOCAL : N2D_AF_INET; b = one_in(16) ? any_word() : 1 + below(2); break;
    case SYS_bind: case SYS_connect: b = filled(SYS_connect); c = one_in(16) ? any_word() : 16;
        if (one_in(3)) b = local_name(), c = 32;
        break;
    case SYS_listen: b = below(4); break;
    case SYS_accept: if (one_in(2)) SC3(SYS_fcntl, a, N2D_F_SETFL, N2D_O_NONBLOCK); /* fall through */
    case SYS_getsockname: case SYS_getpeername: put(8, any_word()); b = one_in(3) ? 0 : b; c = one_in(8) ? pointer() : (u32)data + 32; break;
    case SYS_sendto: d = one_in(16); e = one_in(2) ? 0 : filled(SYS_connect); f = 16; break;
    case SYS_recvfrom: d = one_in(16); e = one_in(2) ? 0 : pointer(); f = (u32)data + 32; put(8, any_word()); break;
    case SYS_setsockopt: case SYS_getsockopt: b = one_in(2) ? 1 : 6; c = 1 + below(5); d = pointer(); e = n == SYS_setsockopt ? size() : pointer(); break;
    case SYS_shutdown: b = below(4); break;
    case SYS_brk: a = one_in(4) ? any_word() : sys_brk(0) + below(100000) - 40000; break;
    case SYS_munmap:
        if (!nareas && !one_in(20)) return;
        a = nareas && !one_in(16) ? areas[below(nareas)] + below(4) * 4096 : any_word();
        b = one_in(6) ? any_word() : 1 + below(20000);
        break;
    case SYS_mmap:
        a = nareas && one_in(2) ? areas[below(nareas)] + below(4) * 4096 : any_word();
        b = one_in(8) ? any_word() : 1 + below(60000);
        c = one_in(3) ? below(9) : 3;
        d = (one_in(2) ? N2D_MAP_PRIVATE : N2D_MAP_SHARED) | (one_in(4) ? 0 : N2D_MAP_ANONYMOUS) | (one_in(4) ? N2D_MAP_FIXED : 0);
        e = desc(FILE);
        f = one_in(2) ? 0 : one_in(2) ? below(4) * 4096 : any_word();
        break;
    case SYS_wait4: a = one_in(4) ? any_word() : (u32)-1; b = one_in(2) ? 0 : pointer(); c = N2D_WNOHANG; break;
    case SYS_fork:
        if (depth >= 3 || !one_in(3)) return;
        break;
    case SYS_poll: a = filled(n); b = one_in(12) ? any_word() : below(17); c = below(4); break;
    case SYS_reboot: a = 2 + below(100); break;
    default: break;
    }
    r = syscall6(n, a, b, c, d, e, f);
    sh->done[n]++;
    if (!IS_ERR(r)) sh->good[n]++;
    if (n == SYS_openat && r >= 0) remember_fd(c & N2D_O_DIRECTORY ? DIR : FILE, r);
    if ((n == SYS_socket || n == SYS_accept) && r >= 0) remember_fd(SOCK, r);
    if (n == SYS_shm_create) remember_fd(FILE, r);
    if (n == SYS_mmap) remember((u32)r);
    if (n == SYS_fork) {
        if (r == 0) {
            u32 k = below(CALLS / 4);
            seed ^= 0x9e3779b9u * (u32)(depth + 1);
            if (!seed) seed = 1;
            while (k-- > 0) one_call(depth + 1);
            sys_exit(0);
        }
        if (r > 0) add_pid(r);
    }
}

static void process(u32 s, const char *dir)
{
    int i, nul, p[2];
    seed = s * 2654435761u ^ 0x5bd1e995u;
    if (!seed) seed = 1;
    for (i = 0; i < 20; i++) rnd();
    nul = sys_open("/dev/null", N2D_O_RDWR);
    for (i = 0; i < 3; i++) sys_dup3(nul, i, 0);
    home = dir;
    if (sys_chdir(dir) < 0) sys_exit(1);
    set_up();
    sys_pipe2(p, N2D_O_NONBLOCK);
    for (i = 1; i < 32; i++) if (!one_in(8)) on_signal(i, handler, 0);
    for (i = 0; i < CALLS; i++) {
        one_call(0);
        sh->calls++;
    }
}

/* ---- supervisor ---- */

static u32 kstat(const char *key)
{
    static char b[512];
    u32 k = str_len(key), v = 0;
    int fd = sys_open("/dev/kstat", 0), n = sys_read(fd, b, sizeof b - 1), i;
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

/* The tree can be deeper than the longest path. Returns 0 if it is gone. */
static int remove_tree(int at, const char *name)
{
    u32 words[256];
    char *b = (char *)words;
    int fd = SC4(SYS_openat, at, name, N2D_O_DIRECTORY, 0), n, i, pass;
    for (pass = 0; fd >= 0 && pass < 2; pass++) {
        sys_lseek(fd, 0, 0);
        while ((n = sys_getdents(fd, b, sizeof words)) > 0)
            for (i = 0; i < n; i += ((struct n2d_dirent *)(b + i))->d_reclen) {
                struct n2d_dirent *d = (struct n2d_dirent *)(b + i);
                if (str_eq(d->d_name, ".") || str_eq(d->d_name, "..")) continue;
                if (d->d_type == 4) remove_tree(fd, d->d_name);
                else SC3(SYS_unlinkat, fd, d->d_name, 0);
            }
    }
    if (fd >= 0) sys_close(fd);
    return SC3(SYS_unlinkat, at, name, N2D_AT_REMOVEDIR);
}

static u32 number(const char *s)
{
    u32 v = 0;
    while (*s >= '0' && *s <= '9') v = v * 10 + (u32)(*s++ - '0');
    return v;
}

int main(int argc, char **argv);
int main(int argc, char **argv)
{
    char dir[64];
    u32 first = argc > 1 ? number(argv[1]) : 1, rounds = argc > 2 ? number(argv[2]) : 20, i, w, t, calls = 0, before, pokes;
    u32 free0, procs0, free1 = 0, bad = 0, slack;
    int k;

    sh = (struct shared *)sys_mmap(0, sizeof *sh, 3, N2D_MAP_SHARED | N2D_MAP_ANONYMOUS, -1, 0);
    snprint(dir, sizeof dir, "%s/fuzz", argc > 3 ? argv[3] : "/tmp");
    dprint(1, "TAP version 13\n");
    boss = sys_getpid();
    free0 = kstat("pages_free");
    procs0 = kstat("procs");
    for (i = 0; i < rounds; i++) {
        dprint(1, "# seed %u\n", first + i);
        memset((void *)sh, 0, sizeof *sh);
        sys_mkdir(dir);
        for (w = 0; w < PROCS; w++) {
            k = sys_fork();
            if (k == 0) {
                process((first + i) * PROCS + w, dir);
                sys_exit(0);
            }
            if (k > 0) sh->pid[w * 8] = k;
        }
        t = now_ms();
        before = pokes = 0;
        while ((k = sys_wait4(-1, NULL, N2D_WNOHANG)) >= 0) {
            if (sh->calls != before) {
                before = sh->calls;
                t = now_ms();
                pokes = 0;
            } else if (now_ms() - t > 20) {             /* all blocked or stopped */
                if (++pokes > 5) break;
                for (w = 0; w < NPIDS; w++)
                    if (sh->pid[w] > boss) {
                        sys_kill(sh->pid[w], N2D_SIGCONT);
                        sys_kill(sh->pid[w], pokes < 3 ? N2D_SIGALRM : N2D_SIGINT);
                    }
                t = now_ms();
            }
            if (k == 0) msleep(5);
        }
        calls += min_u32(sh->calls, PROCS * CALLS);
        /* Whatever still runs, orphans included: everybody but init, our parent and us. */
        for (t = 0; t < 200 && kstat("procs") > procs0; t++) {
            int pid;
            for (pid = 2; pid <= 30000; pid++)
                if (pid != sys_getpid() && pid != sys_getppid()) sys_kill(pid, N2D_SIGKILL);
            while (sys_wait4(-1, NULL, N2D_WNOHANG) > 0) {}
            msleep(5);
        }
        if (remove_tree(N2D_AT_FDCWD, dir) < 0) {
            dprint(1, "# cannot remove %s\n", dir);
            bad++;
        }
        if (argc > 4)
            for (w = 0; w < 1100; w++)
                if (sh->done[w]) dprint(1, "# %u: %u of %u\n", w, sh->good[w], sh->done[w]);
    }
    while (sys_wait4(-1, NULL, N2D_WNOHANG) > 0) {}
    if (kstat("procs") != procs0) bad++;
    dprint(1, "\n%s 1 - survived # %u calls, %u processes left\n", bad ? "not ok" : "ok", calls, kstat("procs") - procs0);
    /* Closed connections keep their buffers for half a minute. A short run on
     * QEMU, where that is real time, does not wait for them. */
    slack = rounds < 50 && !kstat("n2d") ? 16 : 2;
    for (t = 0; t < 400; t++) {
        free1 = kstat("pages_free");
        if (free1 + slack >= free0) break;
        msleep(100);
    }
    if (free1 + slack < free0) bad++;
    dprint(1, "%s 2 - no_leaks # free pages %u -> %u\n1..2\n", free1 + slack < free0 ? "not ok" : "ok", free0, free1);
    return bad != 0;
}
