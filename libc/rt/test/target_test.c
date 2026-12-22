/* Target smoke test, linked with -nostdlib against librt.a only. Mostly plain C
 * operators, so that the compiler emits its own calls and applies its own
 * reading of the comparison results. Exit status 0 on success. */
#include "rt_api.h"
#include "ops.h"

typedef unsigned int uint32_t;
typedef int int32_t;
typedef unsigned long long uint64_t;
typedef long long int64_t;

long sys_write(int fd, const void *buf, unsigned long len);

static const struct vec {
    unsigned char op;
    uint64_t a, b, r;
} vectors[] = {
#include "vectors.h"
};

/* The compiler may call this implicitly (libc's job in the real system; the
 * library itself must not, which test/callgraph.sh checks). */
void *memcpy(void *dst, const void *src, unsigned n);
void *memcpy(void *dst, const void *src, unsigned n)
{
    volatile unsigned char *d = dst;
    const unsigned char *s = src;

    while (n--)
        *d++ = *s++;
    return dst;
}

static float f_of(uint64_t v)
{
    union { uint32_t u; float f; } x;
    x.u = (uint32_t)v;
    return x.f;
}

static double d_of(uint64_t v)
{
    union { uint64_t u; double d; } x;
    x.u = v;
    return x.d;
}

static uint64_t ff(float f) /* NaN results are only compared for NaN-ness */
{
    union { uint32_t u; float f; } x;
    x.f = f;
    return (x.u & 0x7FFFFFFFu) > 0x7F800000u ? 0x7FC00000u : x.u;
}

static uint64_t dd(double d)
{
    union { uint64_t u; double d; } x;
    x.d = d;
    return (x.u & 0x7FFFFFFFFFFFFFFFull) > 0x7FF0000000000000ull
           ? 0x7FF8000000000000ull : x.u;
}

static uint64_t canon(const struct vec *v)
{
    switch (v->op) {
    case OP_ADDSF: case OP_SUBSF: case OP_MULSF: case OP_DIVSF:
    case OP_NEGSF: case OP_TRUNC:
        return ff(f_of(v->r));
    case OP_ADDDF: case OP_SUBDF: case OP_MULDF: case OP_DIVDF:
    case OP_NEGDF: case OP_EXT:
        return dd(d_of(v->r));
    default:
        return v->r;
    }
}

static uint64_t run(int op, uint64_t a, uint64_t b)
{
    float x = f_of(a), y = f_of(b);
    double p = d_of(a), q = d_of(b);
    int64_t sa = (int64_t)a, sb = (int64_t)b;
    int sh = (int)b;

    switch (op) {
    case OP_ADDSF: return ff(x + y);
    case OP_SUBSF: return ff(x - y);
    case OP_MULSF: return ff(x * y);
    case OP_DIVSF: return ff(x / y);
    case OP_CMPSF: return CMPBITS(x, y);
    case OP_NEGSF: return ff(__negsf2(x));
    case OP_EXT: return dd((double)x);
    case OP_FIXSFSI: return (uint64_t)(int64_t)(int32_t)x;
    case OP_FIXSFDI: return (uint64_t)(int64_t)x;
    case OP_FIXUNSSFSI: return (uint32_t)x;
    case OP_FIXUNSSFDI: return (uint64_t)x;
    case OP_ADDDF: return dd(p + q);
    case OP_SUBDF: return dd(p - q);
    case OP_MULDF: return dd(p * q);
    case OP_DIVDF: return dd(p / q);
    case OP_CMPDF: return CMPBITS(p, q);
    case OP_NEGDF: return dd(__negdf2(p));
    case OP_TRUNC: return ff((float)p);
    case OP_FIXDFSI: return (uint64_t)(int64_t)(int32_t)p;
    case OP_FIXDFDI: return (uint64_t)(int64_t)p;
    case OP_FIXUNSDFSI: return (uint32_t)p;
    case OP_FIXUNSDFDI: return (uint64_t)p;
    case OP_MULDI: return a * b;
    case OP_UDIVDI: return a / b;
    case OP_UMODDI: return a % b;
    case OP_DIVDI: return (uint64_t)(sa / sb);
    case OP_MODDI: return (uint64_t)(sa % sb);
    case OP_ASHLDI: return a << sh;
    case OP_LSHRDI: return a >> sh;
    case OP_ASHRDI: return (uint64_t)(sa >> sh);
    case OP_CMPDI: return CMPBITS(sa, sb);
    case OP_UCMPDI: return CMPBITS(a, b);
    case OP_FLOATSISF: return ff((float)(int32_t)a);
    case OP_FLOATSIDF: return dd((double)(int32_t)a);
    case OP_FLOATUNSISF: return ff((float)(uint32_t)a);
    case OP_FLOATUNSIDF: return dd((double)(uint32_t)a);
    case OP_FLOATDISF: return ff((float)sa);
    case OP_FLOATDIDF: return dd((double)sa);
    case OP_FLOATUNDISF: return ff((float)a);
    case OP_FLOATUNDIDF: return dd((double)a);
    case OP_POPCOUNTDI: return (uint64_t)__popcountdi2(a);
    case OP_BSWAPDI: return __bswapdi2(a);
    case OP_CLZDI: return (uint64_t)__clzdi2(a);
    case OP_CTZDI: return (uint64_t)__ctzdi2(a);
    default: return ~0ull;
    }
}

/* "op N vector M" without any library */
static void report(unsigned op, unsigned index)
{
    char s[] = "rt FAIL op 00 vector 00000000\n";
    int i;

    s[11] = (char)('0' + op / 10);
    s[12] = (char)('0' + op % 10);
    for (i = 28; i >= 21; i--) {
        s[i] = (char)('0' + index % 10);
        index /= 10;
    }
    sys_write(1, s, sizeof s - 1);
}

int main(void)
{
    unsigned i, n = sizeof vectors / sizeof vectors[0];
    int bad = 0;

    for (i = 0; i < n; i++) {
        const struct vec *v = &vectors[i];
        if (run(v->op, v->a, v->b) != canon(v)) {
            if (bad < 10)
                report(v->op, i);
            bad++;
        }
    }
    if (!bad) {
        static const char ok[] = "rt target smoke: all vectors ok\n";
        sys_write(1, ok, sizeof ok - 1);
    }
    return bad != 0;
}
