/* The calls qemu-user cannot run. Linked together with the whole library (a
 * check that nothing is missing) and run on our kernel as init (make
 * kernel-test). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <poll.h>
#include <time.h>
#include <termios.h>
#include <utime.h>
#include <sys/procinfo.h>
#include <sys/statfs.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/utsname.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <pty.h>

static int failures;
#define CHECK(c) do { \
        if (!(c)) { \
            printf("posix.c:%d: %s (errno %d)\n", __LINE__, #c, errno); \
            fflush(stdout); \
            failures++; \
        } \
    } while (0)

static volatile sig_atomic_t got;

static void handler(int sig)
{
    got = sig;
}

/* what the window system uses */
static void windowing(void)
{
    static const unsigned int size[2] = { 90, 20 };
    struct sockaddr_un a;
    struct winsize ws;
    int l, c, s, fd, got, p[2];
    char *m, *n, b[16];

    memset(&a, 0, sizeof a);
    a.sun_family = AF_LOCAL;
    strcpy(a.sun_path, "posix");
    l = socket(AF_LOCAL, SOCK_STREAM, 0);
    CHECK(bind(l, (const struct sockaddr *)&a, sizeof a) == 0 && listen(l, 4) == 0);
    c = socket(AF_LOCAL, SOCK_STREAM, 0);
    CHECK(connect(c, (const struct sockaddr *)&a, sizeof a) == 0);
    s = accept(l, NULL, NULL);
    CHECK(s >= 0);
    fd = shm_create(5000);
    CHECK(fd >= 0 && sendfd(c, fd) == 0);
    got = recvfd(s);
    CHECK(got >= 0);
    CHECK(recvfd(s) == -1 && errno == EAGAIN);
    m = mmap(NULL, 5000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    n = mmap(NULL, 5000, PROT_READ | PROT_WRITE, MAP_SHARED, got, 0);
    CHECK(m != MAP_FAILED && n != MAP_FAILED);
    strcpy(m + 4990, "shared");
    CHECK(!strcmp(n + 4990, "shared"));
    munmap(m, 5000);
    munmap(n, 5000);
    close(fd);
    close(got);
    close(c);
    CHECK(read(s, b, 1) == 0);
    close(s);
    close(l);

    CHECK(openpty_n2d(p, size) == 0 && isatty(p[1]));
    CHECK(ioctl(p[1], TIOCGWINSZ, &ws) == 0 && ws.ws_col == 90 && ws.ws_row == 20);
    ws.ws_col = 100;
    CHECK(ioctl(p[0], TIOCSWINSZ, &ws) == 0);
    ws.ws_col = 0;
    CHECK(ioctl(p[1], TIOCGWINSZ, &ws) == 0 && ws.ws_col == 100);
    CHECK(tty_control(p[0], 1) == -1);
    CHECK(write(p[1], "a\n", 2) == 2 && read(p[0], b, sizeof b) == 3 && !memcmp(b, "a\r\n", 3));
    close(p[0]);
    close(p[1]);
}

static void processes(void)
{
    int fds[2], status = 0;
    char buf[64];
    pid_t pid;
    struct pollfd p;

    CHECK(signal(SIGUSR1, handler) == SIG_DFL);
    CHECK(raise(SIGUSR1) == 0 && got == SIGUSR1);
    CHECK(signal(SIGUSR1, SIG_IGN) == handler);

    CHECK(pipe(fds) == 0);
    p.fd = fds[0];
    p.events = POLLIN;
    CHECK(poll(&p, 1, 0) == 0);
    pid = fork();
    CHECK(pid >= 0);
    if (!pid) {
        write(fds[1], "child", 5);
        _exit(getppid() == 1 ? 7 : 8);
    }
    CHECK(poll(&p, 1, 1000) == 1 && (p.revents & POLLIN));
    CHECK(read(fds[0], buf, 5) == 5 && !memcmp(buf, "child", 5));
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 7);
    close(fds[0]);
    close(fds[1]);

    fflush(stdout);
    pid = fork();
    if (!pid)
        abort();
    CHECK(waitpid(pid, &status, 0) == pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);

    CHECK(setenv("MARK", "inherited", 1) == 0);
    pid = fork();
    if (!pid) {
        execlp("init", "init", "child", "two words", (char *)NULL);
        _exit(127);
    }
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 9);
    CHECK(waitpid(-1, &status, WNOHANG) == -1 && errno == ECHILD);
}

static void files(void)
{
    struct stat st;
    struct dirent *e;
    char buf[64], name[] = "/tmp/mXXXXXX";
    DIR *d;
    FILE *f;
    int fd, fd2, found = 0;

    CHECK(mkdir("/tmp/posix", 0777) == 0);
    CHECK(chdir("/tmp/posix") == 0);
    CHECK(getcwd(buf, sizeof buf) == buf && !strcmp(buf, "/tmp/posix"));
    fd = open("f", O_RDWR | O_CREAT | O_TRUNC, 0666);
    CHECK(fd >= 0 && write(fd, "0123456789", 10) == 10 && lseek(fd, 4, SEEK_SET) == 4);
    CHECK(read(fd, buf, 2) == 2 && buf[0] == '4' && buf[1] == '5');
    CHECK(fstat(fd, &st) == 0 && st.st_size == 10 && S_ISREG(st.st_mode));
    CHECK(ftruncate(fd, 3) == 0 && fsync(fd) == 0 && stat("f", &st) == 0 && st.st_size == 3);
    fd2 = dup(fd);
    CHECK(fd2 > fd && close(fd2) == 0);
    CHECK(dup2(fd, 20) == 20 && dup2(20, 20) == 20 && close(20) == 0);
    CHECK(fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 && fcntl(fd, F_GETFD) == FD_CLOEXEC);
    CHECK((fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDWR);
    CHECK(close(fd) == 0);
    CHECK(access("f", F_OK) == 0 && access("nothing", F_OK) == -1 && errno == ENOENT);

    f = fopen("g", "w+");
    CHECK(f && fputs("hello stream\n", f) >= 0 && ftell(f) == 13);
    CHECK(fseek(f, 6, SEEK_SET) == 0 && fgets(buf, sizeof buf, f) && !strcmp(buf, "stream\n"));
    rewind(f);
    CHECK(fgetc(f) == 'h' && ftell(f) == 1);
    CHECK(fseek(f, 0, SEEK_END) == 0 && ftell(f) == 13 && fclose(f) == 0);
    f = tmpfile();
    CHECK(f && fputs("abc", f) >= 0 && fseek(f, 0, SEEK_SET) == 0 && fgetc(f) == 'a');
    if (f)
        fclose(f);
    fd = mkstemp(name);
    CHECK(fd >= 0 && close(fd) == 0 && unlink(name) == 0);

    CHECK(link("f", "l") == 0 && stat("l", &st) == 0 && st.st_nlink == 2 && unlink("l") == 0);
    CHECK(access("f", X_OK) == -1 && errno == EACCES);
    CHECK(chmod("f", 0755) == 0 && access("f", X_OK) == 0 && stat("f", &st) == 0 && (st.st_mode & 07777) == 0755);
    {
        struct utimbuf ub = { 5, 7 };
        struct timeval tv[2] = { { 8, 0 }, { 9, 0 } };
        struct statfs sf;
        struct n2d_procinfo pi;
        CHECK(utime("f", &ub) == 0 && stat("f", &st) == 0 && st.st_mtime == 7);
        CHECK(utimes("f", tv) == 0 && stat("f", &st) == 0 && st.st_mtime == 9);
        CHECK(utimensat(AT_FDCWD, "f", NULL, 0) == 0 && stat("f", &st) == 0 && st.st_mtime != 9);
        CHECK(statfs(".", &sf) == 0 && sf.f_bsize == 4096 && sf.f_blocks > 0);
        CHECK(procinfo(0, &pi) == 0 && pi.pid == 1 && procinfo(1000, &pi) == -1 && errno == ESRCH);
    }

    CHECK(rename("g", "h") == 0 && stat("g", &st) == -1 && stat("h", &st) == 0);
    d = opendir(".");
    CHECK(d != NULL);
    while (d && (e = readdir(d)) != NULL)
        if (!strcmp(e->d_name, "f") || !strcmp(e->d_name, "h"))
            found += e->d_type == DT_REG;
    CHECK(found == 2);
    if (d) {
        rewinddir(d);
        CHECK(readdir(d) != NULL);
        closedir(d);
    }
    CHECK(remove("f") == 0 && remove("h") == 0 && chdir("/") == 0 && remove("/tmp/posix") == 0);
    sync();
}

static void system_calls(void)
{
    struct utsname u;
    struct winsize ws;
    struct termios old, raw;
    struct timespec a, b;
    unsigned char r[32];
    char *p;
    sigset_t set, prev;
    int i, any = 0;

    CHECK(isatty(0) && isatty(1));
    CHECK(tcgetattr(0, &old) == 0 && (old.c_lflag & ICANON) && (old.c_lflag & ECHO));
    raw = old;
    cfmakeraw(&raw);
    CHECK(tcsetattr(0, TCSANOW, &raw) == 0);
    CHECK(tcgetattr(0, &raw) == 0 && !(raw.c_lflag & (ICANON | ECHO)));
    CHECK(tcsetattr(0, TCSANOW, &old) == 0);
    CHECK(tcgetattr(0, &raw) == 0 && raw.c_lflag == old.c_lflag);
    CHECK(ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_col == 80 && ws.ws_row == 25);

    CHECK(clock_gettime(CLOCK_MONOTONIC, &a) == 0);
    CHECK(usleep(20000) == 0);
    CHECK(clock_gettime(CLOCK_MONOTONIC, &b) == 0);
    CHECK((b.tv_sec - a.tv_sec) * 1000000000 + b.tv_nsec - a.tv_nsec >= 20000000);
    CHECK(time(NULL) >= 0 && clock() > 0);

    CHECK(uname(&u) == 0 && u.sysname[0]);
    CHECK(getrandom(r, sizeof r, 0) == (ssize_t)sizeof r && getentropy(r, sizeof r) == 0);
    for (i = 0; i < 32; i++)
        any |= r[i];
    CHECK(any);

    p = mmap(NULL, 100000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(p != MAP_FAILED);
    if (p != MAP_FAILED) {
        CHECK(p[99999] == 0);
        p[99999] = 1;
        CHECK(munmap(p, 100000) == 0);
    }

    got = 0;
    signal(SIGUSR2, handler);
    sigemptyset(&set);
    sigaddset(&set, SIGUSR2);
    CHECK(sigprocmask(SIG_BLOCK, &set, &prev) == 0 && raise(SIGUSR2) == 0 && got == 0);
    CHECK(sigprocmask(SIG_SETMASK, &prev, NULL) == 0 && got == SIGUSR2);
    CHECK(kill(12345, 0) == -1 && errno == ESRCH);
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "child"))
        return !strcmp(argv[2], "two words") && getenv("MARK")
            && !strcmp(getenv("MARK"), "inherited") ? 9 : 10;
    if (getenv("PATH") == NULL)
        setenv("PATH", "/bin", 1);
    processes();
    windowing();
    files();
    system_calls();
    puts(failures ? "posix FAILED" : "posix ok");
    return failures != 0;
}
