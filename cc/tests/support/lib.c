/* Just enough C library for the compiler tests and for running ncc1 itself under
 * qemu-riscv32. A crutch: replaced by libc/ once that is merged. */
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int sys_call(int n, int a, int b, int c, int d);
void __assert_fail(const char *e, const char *file, int line);

int errno;

/* ---- strings ---------------------------------------------------------- */

void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *p = d;
    const unsigned char *q = s;
    if ((((uintptr_t)p | (uintptr_t)q) & 3) == 0)
        for (; n >= 4; n -= 4, p += 4, q += 4)
            *(uint32_t *)p = *(const uint32_t *)q;
    while (n--)
        *p++ = *q++;
    return d;
}

void *mempcpy(void *d, const void *s, size_t n)
{
    return (char *)memcpy(d, s, n) + n;
}

void *memmove(void *d, const void *s, size_t n)
{
    unsigned char *p = d;
    const unsigned char *q = s;
    if (p < q)
        while (n--)
            *p++ = *q++;
    else
        while (n--)
            p[n] = q[n];
    return d;
}

void *memset(void *d, int c, size_t n)
{
    unsigned char *p = d;
    if (((uintptr_t)p & 3) == 0) {
        uint32_t w = (uint32_t)(c & 255) * 0x01010101u;
        for (; n >= 4; n -= 4, p += 4)
            *(uint32_t *)p = w;
    }
    while (n--)
        *p++ = (unsigned char)c;
    return d;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *p = a, *q = b;
    for (; n; n--, p++, q++)
        if (*p != *q)
            return *p < *q ? -1 : 1;
    return 0;
}

void *memchr(const void *s, int c, size_t n)
{
    const unsigned char *p = s;
    for (; n; n--, p++)
        if (*p == (unsigned char)c)
            return (void *)p;
    return NULL;
}

size_t strlen(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

size_t strnlen(const char *s, size_t m)
{
    size_t n = 0;
    while (n < m && s[n])
        n++;
    return n;
}

char *stpcpy(char *d, const char *s)
{
    while ((*d = *s++) != 0)
        d++;
    return d;
}

char *strcpy(char *d, const char *s)
{
    stpcpy(d, s);
    return d;
}

char *strncpy(char *d, const char *s, size_t n)
{
    size_t i = 0;
    for (; i < n && s[i]; i++)
        d[i] = s[i];
    for (; i < n; i++)
        d[i] = 0;
    return d;
}

char *strcat(char *d, const char *s)
{
    stpcpy(d + strlen(d), s);
    return d;
}

char *strncat(char *d, const char *s, size_t n)
{
    char *p = d + strlen(d);
    while (n-- && *s)
        *p++ = *s++;
    *p = 0;
    return d;
}

int strncmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) {
        unsigned char x = (unsigned char)*a, y = (unsigned char)*b;
        if (x != y)
            return x < y ? -1 : 1;
        if (!x)
            break;
    }
    return 0;
}

int strcmp(const char *a, const char *b)
{
    return strncmp(a, b, (size_t)-1);
}

char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c)
            return (char *)s;
        if (!*s)
            return NULL;
    }
}

char *strrchr(const char *s, int c)
{
    const char *r = NULL;
    for (;; s++) {
        if (*s == (char)c)
            r = s;
        if (!*s)
            return (char *)r;
    }
}

char *strstr(const char *s, const char *t)
{
    size_t n = strlen(t);
    for (;; s++) {
        if (strncmp(s, t, n) == 0)
            return (char *)s;
        if (!*s)
            return NULL;
    }
}

size_t strspn(const char *s, const char *set)
{
    size_t n = 0;
    while (s[n] && strchr(set, s[n]))
        n++;
    return n;
}

size_t strcspn(const char *s, const char *set)
{
    size_t n = 0;
    while (s[n] && !strchr(set, s[n]))
        n++;
    return n;
}

char *strpbrk(const char *s, const char *set)
{
    s += strcspn(s, set);
    return *s ? (char *)s : NULL;
}

char *strdup(const char *s)
{
    char *p = malloc(strlen(s) + 1);
    return p ? strcpy(p, s) : NULL;
}

int isdigit(int c) { return c >= '0' && c <= '9'; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isalpha(int c) { return isupper(c) || islower(c); }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isspace(int c) { return c == ' ' || (c >= 9 && c <= 13); }
int isprint(int c) { return c >= 32 && c < 127; }
int ispunct(int c) { return c > 32 && c < 127 && !isalnum(c); }
int iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int toupper(int c) { return islower(c) ? c - 32 : c; }
int tolower(int c) { return isupper(c) ? c + 32 : c; }

/* ---- memory: a bump allocator with size-class free lists --------------- */

struct head {
    size_t size;                /* payload bytes */
    struct head *next;
};

static struct head *freed[32];
static char *brk_cur, *brk_end;

static int size_class(size_t n)         /* n rounded up to 16 << class */
{
    int c = 0;
    while (((size_t)16 << c) < n)
        c++;
    return c;
}

void *malloc(size_t n)
{
    int c;
    struct head *h;
    if (n > 0x40000000u)
        return NULL;
    c = size_class(n);
    h = freed[c];
    if (h) {
        freed[c] = h->next;
        return h + 1;
    }
    n = ((size_t)16 << c) + sizeof *h;
    if (!brk_cur)
        brk_cur = brk_end = (char *)(((uintptr_t)sys_call(214, 0, 0, 0, 0) + 15) & ~(uintptr_t)15);
    if ((size_t)(brk_end - brk_cur) < n) {
        char *want = brk_cur + ((n + 0xffff) & ~(size_t)0xffff);
        if ((char *)sys_call(214, (int)want, 0, 0, 0) != want)
            return NULL;
        brk_end = want;
    }
    h = (struct head *)brk_cur;
    h->size = n - sizeof *h;
    brk_cur += n;
    return h + 1;
}

void free(void *p)
{
    struct head *h = p;
    int c;
    if (!p)
        return;
    h--;
    c = size_class(h->size);
    h->next = freed[c];
    freed[c] = h;
}

void *calloc(size_t n, size_t size)
{
    void *p = malloc(n * size);
    return p ? memset(p, 0, n * size) : NULL;
}

void *realloc(void *p, size_t n)
{
    struct head *h = p;
    void *q;
    if (!p)
        return malloc(n);
    if (h[-1].size >= n)
        return p;
    q = malloc(n);
    if (q) {
        memcpy(q, p, h[-1].size);
        free(p);
    }
    return q;
}

/* ---- processes and numbers -------------------------------------------- */

static void (*at_exit[32])(void);
static int nat_exit;

int atexit(void (*f)(void))
{
    if (nat_exit == 32)
        return -1;
    at_exit[nat_exit++] = f;
    return 0;
}

void exit(int code)
{
    while (nat_exit > 0)
        at_exit[--nat_exit]();
    fflush(NULL);
    _exit(code);
}

void abort(void)
{
    fflush(NULL);
    _exit(134);
}

void __assert_fail(const char *e, const char *file, int line)
{
    fprintf(stderr, "%s:%d: assertion failed: %s\n", file, line, e);
    abort();
}

void (*signal(int sig, void (*f)(int)))(int)
{
    (void)sig;
    (void)f;
    return SIG_DFL;
}

int atoi(const char *s)
{
    int neg = 0, v = 0;
    while (isspace((unsigned char)*s))
        s++;
    if (*s == '-' || *s == '+')
        neg = *s++ == '-';
    while (isdigit((unsigned char)*s))
        v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

int abs(int v) { return v < 0 ? -v : v; }
long labs(long v) { return v < 0 ? -v : v; }
long long llabs(long long v) { return v < 0 ? -v : v; }

static unsigned seed = 1;
void srand(unsigned s) { seed = s; }
int rand(void)
{
    seed = seed * 1103515245u + 12345u;
    return (int)(seed >> 16 & 0x7fff);
}

void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
    char *b = base;
    size_t i, j, k;
    for (i = 1; i < n; i++)
        for (j = i; j > 0 && cmp(b + (j - 1) * size, b + j * size) > 0; j--)
            for (k = 0; k < size; k++) {
                char t = b[(j - 1) * size + k];
                b[(j - 1) * size + k] = b[j * size + k];
                b[j * size + k] = t;
            }
}

double fabs(double x) { return x < 0 ? -x : x == 0 ? 0.0 : x; }
float fabsf(float x) { return x < 0 ? -x : x == 0 ? 0.0f : x; }

double floor(double x)
{
    double t;
    if (!(x > -4503599627370496.0 && x < 4503599627370496.0))
        return x;
    t = (double)(long long)x;
    return t > x ? t - 1 : t;
}

double ceil(double x) { return -floor(-x); }

double sqrt(double x)
{
    double r = x > 1 ? x : 1;
    int i;
    if (!(x > 0))
        return x == 0 ? x : NAN;
    for (i = 0; i < 1100; i++) {
        double n = (r + x / r) / 2;
        if (n >= r)
            break;
        r = n;
    }
    return r;
}

double sin(double x)
{
    double t, s;
    int i;
    x -= floor(x / 6.283185307179586) * 6.283185307179586;
    for (s = t = x, i = 1; i < 25; i++) {
        t *= -x * x / ((2 * i) * (2 * i + 1));
        s += t;
    }
    return s;
}

double cos(double x) { return sin(x + 1.5707963267948966); }

double copysign(double x, double y)
{
    union { double d; unsigned long long u; } a, b;
    a.d = x;
    b.d = y;
    a.u = (a.u & 0x7fffffffffffffffull) | (b.u & 0x8000000000000000ull);
    return a.d;
}

float copysignf(float x, float y)
{
    union { float f; unsigned u; } a, b;
    a.f = x;
    b.f = y;
    a.u = (a.u & 0x7fffffff) | (b.u & 0x80000000);
    return a.f;
}

/* ---- files ------------------------------------------------------------ */

struct FILE {
    int fd, used, writing, unbuffered;
    int have, at;
    char buf[1024];
};

static struct FILE in_file = {0, 1, 0, 0, 0, 0, {0}}, out_file = {1, 1, 1, 0, 0, 0, {0}},
                   err_file = {2, 1, 1, 1, 0, 0, {0}}, files[8];
FILE *stdin = &in_file, *stdout = &out_file, *stderr = &err_file;

ssize_t read(int fd, void *p, size_t n) { return sys_call(63, fd, (int)p, (int)n, 0); }
ssize_t write(int fd, const void *p, size_t n) { return sys_call(64, fd, (int)p, (int)n, 0); }
int close(int fd) { return sys_call(57, fd, 0, 0, 0); }

FILE *fopen(const char *path, const char *mode)
{
    int i, fd, w = mode[0] != 'r';
    for (i = 0; i < 8 && files[i].used; i++)
        ;
    if (i == 8)
        return NULL;
    fd = sys_call(56, -100, (int)path, w ? 01 | 0100 | 01000 : 0, 0666);
    if (fd < 0)
        return NULL;
    memset(&files[i], 0, sizeof files[i]);
    files[i].fd = fd;
    files[i].used = 1;
    files[i].writing = w;
    return &files[i];
}

FILE *freopen(const char *path, const char *mode, FILE *f)
{
    FILE *g;
    fclose(f);
    g = fopen(path, mode);
    if (!g)
        return NULL;
    *f = *g;
    g->used = 0;
    return f;
}

char *tmpnam(char *s)
{
    static int n;
    static char buf[L_tmpnam];
    if (!s)
        s = buf;
    sprintf(s, "/tmp/t%d.%d", sys_call(172, 0, 0, 0, 0), n++);
    return s;
}

static int flush_one(FILE *f)
{
    int done = 0;
    if (!f->used || !f->writing)
        return 0;
    while (done < f->have) {
        int n = write(f->fd, f->buf + done, (size_t)(f->have - done));
        if (n <= 0)
            return EOF;
        done += n;
    }
    f->have = 0;
    return 0;
}

int fflush(FILE *f)
{
    int i;
    if (f)
        return flush_one(f);
    flush_one(stdout);
    for (i = 0; i < 8; i++)
        flush_one(&files[i]);
    return 0;
}

int fclose(FILE *f)
{
    int r = flush_one(f);
    close(f->fd);
    f->used = 0;
    return r;
}

int fputc(int c, FILE *f)
{
    if (f->have == (int)sizeof f->buf && flush_one(f))
        return EOF;
    f->buf[f->have++] = (char)c;
    if (f->unbuffered && flush_one(f))
        return EOF;
    return (unsigned char)c;
}

int fgetc(FILE *f)
{
    if (f->at == f->have) {
        f->at = 0;
        f->have = read(f->fd, f->buf, sizeof f->buf);
        if (f->have <= 0) {
            f->have = 0;
            return EOF;
        }
    }
    return (unsigned char)f->buf[f->at++];
}

int getc(FILE *f) { return fgetc(f); }
int getchar(void) { return fgetc(stdin); }
int putc(int c, FILE *f) { return fputc(c, f); }
int putchar(int c) { return fputc(c, stdout); }

size_t fwrite(const void *p, size_t size, size_t n, FILE *f)
{
    const char *s = p;
    size_t i, total = size * n;
    if (f->unbuffered || total >= sizeof f->buf) {
        flush_one(f);
        for (i = 0; i < total;) {
            int k = write(f->fd, s + i, total - i);
            if (k <= 0)
                return i / size;
            i += (size_t)k;
        }
        return n;
    }
    for (i = 0; i < total; i++)
        if (fputc(s[i], f) == EOF)
            return i / size;
    return n;
}

size_t fread(void *p, size_t size, size_t n, FILE *f)
{
    char *s = p;
    size_t i, total = size * n;
    for (i = 0; i < total; i++) {
        int c = fgetc(f);
        if (c == EOF)
            break;
        s[i] = (char)c;
    }
    return size ? i / size : 0;
}

char *fgets(char *s, int n, FILE *f)
{
    int i = 0, c = 0;
    while (i < n - 1 && c != '\n' && (c = fgetc(f)) != EOF)
        s[i++] = (char)c;
    s[i] = 0;
    return i ? s : NULL;
}

int fputs(const char *s, FILE *f)
{
    size_t n = strlen(s);
    return fwrite(s, 1, n, f) == n ? 0 : EOF;
}

int puts(const char *s)
{
    if (fputs(s, stdout) == EOF)
        return EOF;
    return putchar('\n');
}

int remove(const char *path)
{
    return sys_call(35, -100, (int)path, 0, 0);
}

/* ---- printf ------------------------------------------------------------ */

struct sink {
    FILE *f;
    char *s;
    size_t cap, n;
};

static void out(struct sink *k, int c)
{
    if (k->f)
        fputc(c, k->f);
    else if (k->n + 1 < k->cap)
        k->s[k->n] = (char)c;
    k->n++;
}

static void pad(struct sink *k, int c, int n)
{
    while (n-- > 0)
        out(k, c);
}

static int digits(char *t, unsigned long long v, unsigned base, int upper)
{
    int n = 0;
    do {
        unsigned d = (unsigned)(v % base);
        t[n++] = (char)(d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10);
        v /= base;
    } while (v);
    return n;                           /* least significant first */
}

/* |v| in %f form with prec digits; good for about 15 significant digits. */
static int fixed(char *t, double v, int prec)
{
    unsigned long long ip, fp;
    double scale = 1;
    char d[32];
    int n = 0, k, i, zeros = 0;
    while (v >= 1e18 && zeros < 300) {
        v /= 10;
        zeros++;
    }
    if (prec > 17)
        prec = 17;
    for (i = 0; i < prec; i++)
        scale *= 10;
    ip = (unsigned long long)v;
    v = (v - (double)ip) * scale;
    fp = (unsigned long long)v;
    v -= (double)fp;
    if (v > 0.5 || (v == 0.5 && ((prec ? fp : ip) & 1)))
        fp++;
    if ((double)fp >= scale) {
        fp = prec ? fp - (unsigned long long)scale : 0;
        ip++;
    }
    k = digits(d, ip, 10, 0);
    while (k)
        t[n++] = d[--k];
    while (zeros-- > 0)
        t[n++] = '0';
    if (prec) {
        t[n++] = '.';
        k = digits(d, fp, 10, 0);
        for (i = k; i < prec; i++)
            t[n++] = '0';
        while (k)
            t[n++] = d[--k];
    }
    return n;
}

static int exponent(char *t, double v, int prec, int upper)
{
    int e = 0, n;
    char d[8];
    if (v > 0) {
        while (v >= 10) {
            v /= 10;
            e++;
        }
        while (v < 1) {
            v *= 10;
            e--;
        }
    }
    n = fixed(t, v, prec);
    if (t[0] == '1' && t[1] == '0' && (n == 2 || t[2] == '.')) {
        n = fixed(t, 1.0, prec);
        e++;
    }
    t[n++] = upper ? 'E' : 'e';
    t[n++] = e < 0 ? '-' : '+';
    if (e < 0)
        e = -e;
    if (e < 10)
        t[n++] = '0';
    e = digits(d, (unsigned long long)e, 10, 0);
    while (e)
        t[n++] = d[--e];
    return n;
}

static int general(char *t, double v, int prec, int upper, int alt)
{
    int e = 0, n, i;
    double w = v;
    if (prec == 0)
        prec = 1;
    if (v > 0) {
        double lim = 10;
        while (w >= 10) {
            w /= 10;
            e++;
        }
        while (w < 1) {
            w *= 10;
            e--;
        }
        for (i = 1; i < prec; i++)
            lim /= 1;
        (void)lim;
    }
    if (e < -4 || e >= prec) {
        n = exponent(t, v, prec - 1, upper);
        if (!alt) {
            int x = 0, y;
            while (t[x] != 'e' && t[x] != 'E')
                x++;
            y = x;
            if (memchr(t, '.', (size_t)x)) {
                while (t[y - 1] == '0')
                    y--;
                if (t[y - 1] == '.')
                    y--;
            }
            memmove(t + y, t + x, (size_t)(n - x));
            n -= x - y;
        }
        return n;
    }
    n = fixed(t, v, prec - 1 - e);
    if (!alt && memchr(t, '.', (size_t)n)) {
        while (t[n - 1] == '0')
            n--;
        if (t[n - 1] == '.')
            n--;
    }
    return n;
}

static void format(struct sink *k, const char *fmt, va_list ap)
{
    for (; *fmt; fmt++) {
        int left = 0, zero = 0, plus = 0, space = 0, alt = 0, width = 0, prec = -1, lng = 0, n = 0;
        int sign = 0, i, c;
        char t[400];
        const char *s, *prefix = "";
        unsigned long long v;

        if (*fmt != '%') {
            out(k, *fmt);
            continue;
        }
        for (fmt++;; fmt++) {
            if (*fmt == '-') left = 1;
            else if (*fmt == '0') zero = 1;
            else if (*fmt == '+') plus = 1;
            else if (*fmt == ' ') space = 1;
            else if (*fmt == '#') alt = 1;
            else break;
        }
        if (*fmt == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                left = 1;
                width = -width;
            }
            fmt++;
        } else {
            while (isdigit((unsigned char)*fmt))
                width = width * 10 + (*fmt++ - '0');
        }
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') {
                prec = va_arg(ap, int);
                fmt++;
            } else {
                while (isdigit((unsigned char)*fmt))
                    prec = prec * 10 + (*fmt++ - '0');
            }
        }
        for (;; fmt++) {
            if (*fmt == 'l') lng++;
            else if (*fmt == 'h') lng--;
            else if (*fmt == 'j') lng = 2;
            else if (*fmt != 'z' && *fmt != 't' && *fmt != 'L') break;
        }
        c = *fmt;
        switch (c) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'p':
            if (c == 'd' || c == 'i') {
                long long x = lng >= 2 ? va_arg(ap, long long) : va_arg(ap, int);
                if (lng == -1) x = (short)x;
                if (lng <= -2) x = (signed char)x;
                sign = x < 0 ? '-' : plus ? '+' : space ? ' ' : 0;
                v = x < 0 ? 0 - (unsigned long long)x : (unsigned long long)x;
            } else {
                v = lng >= 2 ? va_arg(ap, unsigned long long) : va_arg(ap, unsigned);
                if (lng == -1) v = (unsigned short)v;
                if (lng <= -2) v = (unsigned char)v;
            }
            if (c == 'p' || (alt && v && c == 'x'))
                prefix = "0x";
            else if (alt && v && c == 'X')
                prefix = "0X";
            if (!(v == 0 && prec == 0))
                n = digits(t, v, c == 'o' ? 8 : c == 'x' || c == 'X' || c == 'p' ? 16 : 10, c == 'X');
            if (alt && c == 'o' && prec <= n && (n == 0 || t[n - 1] != '0'))
                t[n++] = '0';
            i = prec > n ? prec - n : 0;
            width -= n + i + (sign != 0) + (int)strlen(prefix);
            if (zero && !left && prec < 0) {
                i = width > 0 ? width : 0;
                width = 0;
            }
            if (!left) pad(k, ' ', width);
            if (sign) out(k, sign);
            while (*prefix) out(k, *prefix++);
            pad(k, '0', i);
            while (n) out(k, t[--n]);
            if (left) pad(k, ' ', width);
            break;
        case 'c':
            c = va_arg(ap, int);
            if (!left) pad(k, ' ', width - 1);
            out(k, c);
            if (left) pad(k, ' ', width - 1);
            break;
        case 's':
            s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            n = (int)strnlen(s, prec < 0 ? 0x7fffffff : (size_t)prec);
            if (!left) pad(k, ' ', width - n);
            for (i = 0; i < n; i++) out(k, s[i]);
            if (left) pad(k, ' ', width - n);
            break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': {
            double x = va_arg(ap, double);
            union { double d; unsigned long long u; } b;
            b.d = x;
            sign = b.u >> 63 ? '-' : plus ? '+' : space ? ' ' : 0;
            b.u &= 0x7fffffffffffffffull;
            x = b.d;
            if (prec < 0) prec = 6;
            if (b.u >= 0x7ff0000000000000ull) {
                memcpy(t, b.u == 0x7ff0000000000000ull ? "inf" : "nan", 3);
                n = 3;
                zero = 0;
            } else if (c == 'f' || c == 'F') {
                n = fixed(t, x, prec);
            } else if (c == 'e' || c == 'E') {
                n = exponent(t, x, prec, c == 'E');
            } else {
                n = general(t, x, prec, c == 'G', alt);
            }
            width -= n + (sign != 0);
            if (!left && !zero) pad(k, ' ', width);
            if (sign) out(k, sign);
            if (!left && zero) pad(k, '0', width);
            for (i = 0; i < n; i++) out(k, t[i]);
            if (left) pad(k, ' ', width);
            break;
        }
        case 'n':
            *va_arg(ap, int *) = (int)k->n;
            break;
        case 0:
            return;
        default:
            out(k, c);
            break;
        }
    }
}

int vfprintf(FILE *f, const char *fmt, va_list ap)
{
    struct sink k;
    int buffered = !f->unbuffered;
    k.f = f;
    k.s = NULL;
    k.cap = k.n = 0;
    f->unbuffered = 0;
    format(&k, fmt, ap);
    f->unbuffered = !buffered;
    if (!buffered)
        flush_one(f);
    return (int)k.n;
}

int vsnprintf(char *s, size_t n, const char *fmt, va_list ap)
{
    struct sink k;
    k.f = NULL;
    k.s = s;
    k.cap = n;
    k.n = 0;
    format(&k, fmt, ap);
    if (n)
        s[k.n < n ? k.n : n - 1] = 0;
    return (int)k.n;
}

int vprintf(const char *fmt, va_list ap) { return vfprintf(stdout, fmt, ap); }
int vsprintf(char *s, const char *fmt, va_list ap) { return vsnprintf(s, 0x7fffffff, fmt, ap); }

int printf(const char *fmt, ...)
{
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vprintf(fmt, ap);
    va_end(ap);
    return n;
}

int fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vfprintf(f, fmt, ap);
    va_end(ap);
    return n;
}

int sprintf(char *s, const char *fmt, ...)
{
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsprintf(s, fmt, ap);
    va_end(ap);
    return n;
}

int snprintf(char *s, size_t m, const char *fmt, ...)
{
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(s, m, fmt, ap);
    va_end(ap);
    return n;
}

void perror(const char *s)
{
    fprintf(stderr, "%s: error\n", s);
}
