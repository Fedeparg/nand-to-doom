/* Buffered streams on real files: the same random operations on a glibc stream
 * and on ours must give the same results and the same files. */
#include <fcntl.h>
#include <unistd.h>
#include "t.h"

typedef struct n2d_file NFILE;
NFILE *n2d_fopen(const char *, const char *);
NFILE *n2d_freopen(const char *, const char *, NFILE *);
NFILE *n2d_fdopen(int, const char *);
int n2d_fclose(NFILE *);
int n2d_fflush(NFILE *);
size_t n2d_fread(void *, size_t, size_t, NFILE *);
size_t n2d_fwrite(const void *, size_t, size_t, NFILE *);
int n2d_fgetc(NFILE *);
int n2d_fputc(int, NFILE *);
int n2d_ungetc(int, NFILE *);
char *n2d_fgets(char *, int, NFILE *);
int n2d_fputs(const char *, NFILE *);
int n2d_fprintf(NFILE *, const char *, ...);
int n2d_fscanf(NFILE *, const char *, ...);
int n2d_fseek(NFILE *, long, int);
long n2d_ftell(NFILE *);
void n2d_rewind(NFILE *);
int n2d_feof(NFILE *);
int n2d_ferror(NFILE *);
int n2d_setvbuf(NFILE *, char *, int, size_t);
NFILE *n2d_tmpfile(void);
int n2d_remove(const char *);
int n2d_mkstemp(char *);

static char pa[600], pb[600];

static size_t slurp(const char *path, unsigned char *buf, size_t max)
{
    FILE *f = fopen(path, "rb");
    size_t n;
    if (!f)
        return (size_t)-1;
    n = fread(buf, 1, max, f);
    fclose(f);
    return n;
}

#define MAXFILE (1 << 20)
static unsigned char ca[MAXFILE], cb[MAXFILE];

static void session(void)
{
    static const char *modes[] = { "r", "w", "a", "r+", "w+", "a+", "rb", "wb+" };
    const char *mode = modes[rn(8)];
    int canread = mode[0] == 'r' || strchr(mode, '+') != NULL;
    int canwrite = mode[0] != 'r' || strchr(mode, '+') != NULL;
    /* the initial position of an append stream is implementation-defined
     * (glibc: the end for "a"; ours: 0): don't depend on it */
    int known = mode[0] != 'a';
    unsigned init = rn(3) ? rn(200) : rn(9000), i;
    FILE *g, *a, *b;
    NFILE *m;
    int last = 0, ops;    /* 1 = read, 2 = write, 0 = positioned */
    size_t na, nb;

    a = fopen(pa, "wb");
    b = fopen(pb, "wb");
    for (i = 0; i < init; i++) {
        int c = rn(8) ? "0123456789 abc"[rn(14)] : '\n';
        fputc(c, a);
        fputc(c, b);
    }
    fclose(a);
    fclose(b);
    g = fopen(pa, mode);
    m = n2d_fopen(pb, mode);
    CHECK(g && m, "fopen %s", mode);
    if (!g || !m)
        return;
    if (rn(2)) {
        static const int kinds[] = { _IOFBF, _IOLBF, _IONBF };
        int kind = kinds[rn(3)];
        size_t size = 1 + (rn(2) ? rn(16) : rn(600));
        /* our constants are the same as glibc's */
        setvbuf(g, NULL, kind, size);
        CHECK(n2d_setvbuf(m, NULL, kind, size) == 0, "setvbuf");
    }
    for (ops = (int)rn(60); ops >= 0; ops--) {
        unsigned op = rn(12);
        static unsigned char x[3000], y[3000];
        unsigned len = rn(5) ? rn(40) : rn(2500);
        int reading = op < 5, writing = op >= 5 && op < 9;

        if ((reading && !canread) || (writing && !canwrite))
            continue;
        /* C99 7.19.5.3p6: position between a write and a read and back */
        if ((reading && last == 2) || (writing && last == 1)) {
            /* absolute, not SEEK_CUR: glibc can lose its place after a
             * different character was pushed back */
            long p = ftell(g), q = n2d_ftell(m);
            if (known)
                CHECK(p == q, "turnaround ftell %ld/%ld", p, q);
            CHECK(fseek(g, p, SEEK_SET) == 0 && n2d_fseek(m, known ? q : p, SEEK_SET) == 0, "turnaround");
            known = 1;
            last = 0;
        }
        switch (op) {
        case 0: {
            unsigned size = 1 + rn(5);
            size_t r1, r2;
            len /= size;
            memset(x, 1, sizeof x);
            memset(y, 1, sizeof y);
            r1 = fread(x, size, len, g);
            r2 = n2d_fread(y, size, len, m);
            CHECK(r1 == r2 && !memcmp(x, y, r1 * size), "fread %u*%u: %zu/%zu", size, len, r1, r2);
            break;
        }
        case 1: {
            int c = fgetc(g), d = n2d_fgetc(m);
            CHECK(c == d, "fgetc %d/%d", c, d);
            break;
        }
        case 2: {
            int c = fgetc(g), d = n2d_fgetc(m);
            CHECK(c == d, "fgetc %d/%d", c, d);
            if (c != EOF) {
                int u = rn(2) ? c : 'Q';
                CHECK(ungetc(u, g) == u && n2d_ungetc(u, m) == u, "ungetc");
                if (rn(2)) {
                    c = fgetc(g);
                    d = n2d_fgetc(m);
                    CHECK(c == d && c == u, "after ungetc %d/%d", c, d);
                } else {
                    long p = ftell(g), q = n2d_ftell(m);
                    CHECK(p == q, "ftell after ungetc %ld/%ld", p, q);
                }
            }
            break;
        }
        case 3: {
            int n = 1 + (int)rn(100);
            char *r1 = fgets((char *)x, n, g), *r2 = n2d_fgets((char *)y, n, m);
            CHECK(!r1 == !r2 && (!r1 || !strcmp((char *)x, (char *)y)), "fgets %d", n);
            break;
        }
        case 4: {
            int u = 0, v = 0;
            int r1 = fscanf(g, "%d", &u), r2 = n2d_fscanf(m, "%d", &v);
            CHECK(r1 == r2 && u == v, "fscanf %d/%d %d/%d", r1, r2, u, v);
            break;
        }
        case 5:
            for (i = 0; i < len; i++)
                x[i] = rn(10) ? (unsigned char)('a' + rn(26)) : '\n';
            CHECK(fwrite(x, 1, len, g) == n2d_fwrite(x, 1, len, m), "fwrite");
            break;
        case 6: {
            int c = 'A' + (int)rn(26);
            CHECK(fputc(c, g) == n2d_fputc(c, m), "fputc");
            break;
        }
        case 7: {
            const char *s = rn(2) ? "line\n" : "word ";
            CHECK((fputs(s, g) >= 0) == (n2d_fputs(s, m) >= 0), "fputs");
            break;
        }
        case 8: {
            int v = (int)rnd();
            CHECK(fprintf(g, "<%d %s>", v, "z") == n2d_fprintf(m, "<%d %s>", v, "z"), "fprintf");
            break;
        }
        case 9: {
            int whence = (int)rn(3);
            long off = whence == SEEK_SET ? (long)rn(init + 10)
                       : whence == SEEK_CUR ? (long)rn(100) - 50 : (long)rn(100) - 60;
            int r1, r2;
            if (!known && whence == SEEK_CUR) {
                whence = SEEK_SET;
                off = 0;
            }
            r1 = fseek(g, off, whence);
            r2 = n2d_fseek(m, off, whence);
            CHECK(r1 == r2, "fseek %ld %d mode %s: %d/%d", off, whence, mode, r1, r2);
            if (!r1) {
                known = 1;
            } else {
                /* glibc's position can move on a failed seek: resynchronise */
                CHECK(fseek(g, 0, SEEK_SET) == 0 && n2d_fseek(m, 0, SEEK_SET) == 0, "resync");
                known = 1;
            }
            last = 0;
            break;
        }
        case 10: {
            long p = ftell(g), q = n2d_ftell(m);
            if (known)
                CHECK(p == q, "ftell %ld/%ld mode %s", p, q, mode);
            break;
        }
        default:
            if (last == 2 || !canread) {
                CHECK(fflush(g) == 0 && n2d_fflush(m) == 0, "fflush");
                last = 0;
            }
            break;
        }
        if (reading)
            last = 1;
        if (writing) {
            last = 2;
            if (op != 5 || len)     /* an empty write does not move to the end */
                known = 1;
        }
        CHECK(!!feof(g) == !!n2d_feof(m), "feof after op %u mode %s", op, mode);
        CHECK(!ferror(g) && !n2d_ferror(m), "ferror after op %u", op);
    }
    fclose(g);
    CHECK(n2d_fclose(m) == 0, "fclose");
    na = slurp(pa, ca, MAXFILE);
    nb = slurp(pb, cb, MAXFILE);
    CHECK(na == nb && !memcmp(ca, cb, na), "file contents differ mode %s (%zu/%zu)", mode, na, nb);
}

int main(int argc, char **argv)
{
    long it;
    NFILE *f;
    char buf[64];
    T_INIT();
    snprintf(pa, sizeof pa, "%s/stdio_a.tmp", t_dir);
    snprintf(pb, sizeof pb, "%s/stdio_b.tmp", t_dir);

    for (it = 0; it < 1500 * t_scale; it++)
        session();

    remove(pb);
    CHECK(n2d_fopen(pb, "r") == NULL && n2d_errno == ENOENT, "fopen missing");
    CHECK(n2d_fopen(pa, "q") == NULL && n2d_errno == EINVAL, "bad mode");
    f = n2d_fopen(pb, "wx");
    CHECK(f && n2d_fputs("one", f) >= 0, "wx");
    CHECK(n2d_fgetc(f) == EOF && n2d_ferror(f), "read on write-only");
    f = n2d_freopen(pb, "r", f);
    CHECK(f && n2d_fgets(buf, sizeof buf, f) && !strcmp(buf, "one"), "freopen");
    n2d_rewind(f);
    CHECK(n2d_fgetc(f) == 'o', "rewind");
    CHECK(n2d_fclose(f) == 0, "close");
    CHECK(n2d_fopen(pb, "wx") == NULL && n2d_errno == EEXIST, "wx exists");
    f = n2d_tmpfile();
    CHECK(f != NULL, "tmpfile");
    if (f) {
        CHECK(n2d_fputs("abc", f) >= 0 && n2d_fseek(f, 0, SEEK_SET) == 0
              && n2d_fgets(buf, sizeof buf, f) && !strcmp(buf, "abc"), "tmpfile io");
        n2d_fclose(f);
    }
    {
        int fds[2];
        CHECK(pipe(fds) == 0, "pipe");
        f = n2d_fdopen(fds[1], "w");
        n2d_fprintf(f, "%s", "buffered");
        fcntl(fds[0], F_SETFL, O_NONBLOCK);
        CHECK(read(fds[0], buf, sizeof buf) < 0, "written before flush");
        n2d_fflush(NULL);
        CHECK(read(fds[0], buf, sizeof buf) == 8, "fflush(NULL)");
        n2d_fclose(f);
        close(fds[0]);
    }
    /* an old error on the stream does not make later calls fail */
    f = n2d_fopen(pb, "w");
    n2d_fputs("abc\ndef", f);
    CHECK(n2d_fgetc(f) == EOF && n2d_ferror(f), "read on write-only");
    CHECK(n2d_fprintf(f, "%d", 42) == 2 && n2d_ferror(f), "fprintf after an error");
    n2d_fclose(f);
    f = n2d_fopen(pb, "r");
    CHECK(n2d_fputs("x", f) == EOF && n2d_ferror(f), "write on read-only");
    memset(buf, 0, sizeof buf);
    CHECK(n2d_fread(buf, 1, 2, f) == 2 && !strcmp(buf, "ab"), "fread after an error");
    CHECK(n2d_fgets(buf, sizeof buf, f) && !strcmp(buf, "c\n"), "fgets after an error");
    CHECK(n2d_fgets(buf, sizeof buf, f) && !strcmp(buf, "def42"), "last line after an error");
    CHECK(!n2d_fgets(buf, sizeof buf, f) && n2d_ferror(f), "fgets at the end");
    n2d_fclose(f);
    {   /* fdopen "a" appends even if fd was not opened for that */
        int fd = open(pb, O_RDWR);
        f = n2d_fdopen(fd, "a");
        CHECK(f && (fcntl(fd, F_GETFL) & O_APPEND), "fdopen sets O_APPEND");
        n2d_fputs("END", f);
        n2d_fclose(f);
        CHECK(slurp(pb, ca, MAXFILE) == 12 && !memcmp(ca, "abc\ndef42END", 12), "fdopen append");
    }
    CHECK(n2d_remove(pb) == 0, "remove");
    remove(pa);
    return t_done("stdio");
}
