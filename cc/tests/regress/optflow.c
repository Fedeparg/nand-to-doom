/* Control flow the optimiser transforms: loops, inlining, tail calls, values kept
 * around calls, phis that swap or lose copies, irreducible graphs. */
#include <stdio.h>
#include <string.h>

/* ---- loops: the limit test may be rewritten in terms of a pointer ---------- */

static int data[10] = { 3, 1, 4, 1, 5, 9, 2, 6, 5, 3 };

static int past_the_end(int n)          /* n can be far larger than the object */
{
    int i, s = 0;
    for (i = 0; i < n; i++) {
        if (data[i] == 9)
            break;
        s += data[i];
    }
    return s * 100 + i;
}

static int wraps(unsigned char from, unsigned char to)
{
    unsigned char i;
    int n = 0;
    for (i = from; i != to; i++)
        n += i;
    return n;
}

static unsigned down(unsigned n)
{
    unsigned s = 0;
    while (n-- > 0)
        s = s * 3 + n;
    return s;
}

static int never(int n)
{
    int i, s = 7;
    for (i = 5; i < n; i += 3)
        s += i;
    return s + i;
}

static int strides(const short *p, int n, int step)
{
    int i, s = 0;
    for (i = 0; i < n; i += step)
        s = s * 2 + p[i] + p[i + 1] * i;
    return s;
}

static int nested(int a[5][7])
{
    int i, j, s = 0;
    for (i = 0; i < 5; i++)
        for (j = 6; j >= 0; j--) {
            if (a[i][j] == 13)
                continue;
            if (a[i][j] == 30)
                goto out;
            s += a[i][j] * (i + 1) - j;
        }
out:
    return s * 100 + i * 10 + j;
}

static int guarded_division(int n, int d)       /* the division must not leave the loop */
{
    int i, s = 0;
    for (i = 0; i < n; i++)
        if (d)
            s += 1000 / d + i;
    return s;
}

static const int *null_when_empty(const int *p, int n, int *sum)
{
    int i;
    for (i = 0; i < n; i++)
        *sum += *p;                     /* p is NULL when n is 0 */
    return p;
}

/* ---- phis ------------------------------------------------------------------ */

static unsigned fib(int n)
{
    unsigned a = 0, b = 1, t;
    while (n-- > 0) {
        t = a + b;
        a = b;
        b = t;
    }
    return a;
}

static int swaps(int n, int a, int b, int c)
{
    while (n--) {
        int t = a;
        a = b;
        b = c;
        c = t;
        if (n & 1) {
            t = a;
            a = b;
            b = t;
        }
    }
    return a * 100 + b * 10 + c;
}

static int lost_copy(int n)
{
    int x = 1, y;
    do {
        y = x;
        x = x + 1;
    } while (x < n);
    return y * 100 + x;
}

static int irreducible(int n, int at)
{
    int s = 0;
    if (at)
        goto middle;
top:
    s += 3;
    if (s > 50)
        return s;
middle:
    s += n;
    n--;
    if (n > 0)
        goto top;
    return -s;
}

/* ---- calls ----------------------------------------------------------------- */

static int trace;
int note(int x) { trace = trace * 7 + x; return x; }
int (*volatile hidden)(int) = note;

static int around_calls(int a, int b, int c, int d, int e, int f, int g, int h)
{
    int i, x = a * b, y = c * d, z = e * f, w = g * h, v = a + h, u = b - g;
    int p = a ^ c, q = b ^ d, r = e ^ g, s = f ^ h;
    for (i = 0; i < 4; i++) {
        x += hidden(y);
        y ^= z + i;
        if (i == 2)
            z += hidden(w) + hidden(v);
        w -= u;
    }
    return x + y * 2 + z * 3 + w * 4 + v * 5 + u * 6 + p * 7 + q * 8 + r * 9 + s * 10;
}

static int rare_call(int n, int a, int b)
{
    int i, s = 0;
    for (i = 0; i < n; i++) {
        s += a * i + b;
        if (s < 0)
            s += hidden(a) + hidden(b);
    }
    return s + a + b;
}

int even(unsigned n);
int odd(unsigned n) { return n ? even(n - 1) : 0; }
int even(unsigned n) { return n ? odd(n - 1) : 1; }

int tail_args(int a, int b, int c, int n)       /* arguments change places */
{
    if (!n)
        return a * 100 + b * 10 + c;
    return tail_args(b, c, a, n - 1);
}

int many(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j)
{
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j;
}
int tail_stack(int a, int b) { return many(b, a, a, b, a, b, a, b, a + b, a - b); }

int read_it(int *p) { return *p + 1; }
int tail_local(int a) { int x = a * 3; return read_it(&x); }    /* not a tail call */

struct big { int v[6]; };
struct big make(int a) { struct big b; int i; for (i = 0; i < 6; i++) b.v[i] = a + i; return b; }
struct big tail_struct(int a) { return make(a + 1); }
static int sum_big(struct big b) { b.v[0] = 0; return b.v[0] + b.v[1] + b.v[5]; }

/* ---- inlining -------------------------------------------------------------- */

static int clamp(int x, int lo, int hi) { if (x < lo) return lo; if (x > hi) return hi; return x; }
static void bump(int *p) { *p += 1; }
static int fact(int n) { return n < 2 ? 1 : n * fact(n - 1); }
static int counter(void) { static int n; return ++n; }
static int own_buffer(int c) { char b[8]; memset(b, c, sizeof b); b[7] = 0; return (int)strlen(b) + b[3]; }
static void endless(int n) { for (;;) { if (--n < 0) return; hidden(n); } }
static short narrow(int x) { return (short)x; }
static int param(int x) { x *= 2; { int *p = &x; *p += 1; } return x; }

static int inlined(int n)
{
    int i, s = 0, k = 0;
    for (i = 0; i < n; i++) {
        s += clamp(i * 5 - 9, -3, 20);
        bump(&k);
        s += own_buffer('a' + i) + narrow(40000 + i) + param(i);
        counter();
    }
    endless(3);
    return s * 10 + k + fact(5) + counter();
}

/* ---- switches -------------------------------------------------------------- */

static int machine(const char *code)
{
    int acc = 0, x = 0;
    for (;;)
        switch (*code++) {
        case 'a': acc += 1; break;
        case 'b': acc *= 2; break;
        case 'c': x = acc; continue;
        case 'd': acc -= x;             /* fall through */
        case 'e': acc ^= 5; break;
        case 'f': if (acc > 10) return acc; break;
        case 'z': case 0: return -acc;
        default: acc = acc * 3 + code[-1];
        }
}

static const char *sparse(unsigned x)
{
    switch (x) {
    case 0: return "zero";
    case 10: return "ten";
    case 1000: return "thousand";
    case 0x7fffffff: return "max";
    case 0x80000000u: return "min";
    case 0xffffffffu: return "ones";
    }
    return "other";
}

/* ---- reduced from miscompiled or refused programs ------------------------- */

void through_null(void) { ((void (*)(void))0)(); }      /* a tail call without a symbol; never run */

static char text[] = "10.20.30";
static int address_as_condition(int n)  /* the branch tests an address that is also used later */
{
    const char *p = text;
    int i, s = 0;
    for (i = 0; i < n; i++) {
        s = s * 256 + (p ? *p : 0);
        if (p)
            p = p[1] ? p + 1 : p;
    }
    return s + (p == text + 1) * 2 + (p == text + 3);
}

double slowly(double d, int n) { return n == 0 ? d : d + slowly(d, n - 1); }
static int sign_only(void)              /* only the high word of a run-time call's result */
{
    union { double d; unsigned w[2]; } u;
    u.d = slowly(-0.0, 10) + slowly(-1.5, 3);
    return (int)(u.w[1] >> 31);
}

static void *caller(void) __attribute__((noinline));
static void *caller(void) { return __builtin_return_address(0); }
static void *wrapped(int) __attribute__((noinline));
static void *wrapped(int i) { return (char *)caller() + i; }

int main(void)
{
    static short sh[20];
    int a[5][7], i, j, s = 0;

    printf("%d %d %d\n", past_the_end(5), past_the_end(1 << 30), past_the_end(0x7fffffff));
    printf("%d %d %u %d %d\n", wraps(250, 4), wraps(9, 9), down(9), never(5), never(18));
    for (i = 0; i < 20; i++)
        sh[i] = (short)(i * 2713);
    printf("%d %d\n", strides(sh, 19, 1), strides(sh, 19, 3));
    for (i = 0; i < 5; i++)
        for (j = 0; j < 7; j++)
            a[i][j] = i * 7 + j;
    printf("%d\n", nested(a));
    a[4][2] = 1;
    printf("%d\n", nested(a));
    printf("%d %d\n", guarded_division(5, 0), guarded_division(5, 7));
    i = null_when_empty(NULL, 0, &s) == NULL;
    printf("%d %d\n", i, s);
    printf("%u %d %d %d\n", fib(40), swaps(7, 1, 2, 3), lost_copy(9), lost_copy(0));
    printf("%d %d %d\n", irreducible(20, 0), irreducible(4, 1), irreducible(9, 1));
    s = around_calls(1, 2, 3, 4, 5, 6, 7, 8);
    printf("%d %d\n", s, trace);
    s = rare_call(10, 3, 4);
    s = s * 1000 + rare_call(4, -5, 2);
    printf("%d %d\n", s, trace);
    printf("%d %d %d\n", odd(100001), even(100001), tail_args(1, 2, 3, 100000));
    printf("%d %d\n", tail_stack(3, 8), tail_local(5));
    printf("%d %d\n", tail_struct(4).v[5], sum_big(make(7)));
    s = inlined(6);
    printf("%d %d\n", s, trace);
    printf("%d %d %d\n", machine("aabbcaadef"), machine("aabbbbf"), machine("aqcdz"));
    i = wrapped(0) == wrapped(0);
    printf("%d %d %d %d\n", address_as_condition(2), address_as_condition(9), sign_only(), i);
    printf("%s %s %s %s %s %s %s\n", sparse(0), sparse(10), sparse(11), sparse(1000),
           sparse(0x7fffffff), sparse(0x80000000u), sparse(0xffffffffu));
    return 0;
}
