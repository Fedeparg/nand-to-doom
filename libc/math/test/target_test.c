/* Target smoke test, linked with -nostdlib against libm.a and librt.a only.
 * Every result must have the bits of the host build. Exit status 0 on success. */
#include "n2d_math.h"
#include "ops.h"

long sys_write(int fd, const void *buf, unsigned long len);

/* the compiler may call this implicitly; libc's job in the real system */
void *memcpy(void *dst, const void *src, unsigned n);
void *memcpy(void *dst, const void *src, unsigned n)
{
    volatile unsigned char *d = dst;
    const unsigned char *s = src;

    while (n--)
        *d++ = *s++;
    return dst;
}

static const struct vec {
    int op;
    vbits a, b, r;
} vectors[] = {
#include "vectors.h"
};

#define NVEC ((int)(sizeof vectors / sizeof vectors[0]))

static void put(const char *s)
{
    unsigned n = 0;

    while (s[n])
        n++;
    sys_write(1, s, n);
}

static void put_hex(vbits v)
{
    char s[20];
    int i;

    s[0] = ' ';
    for (i = 0; i < 16; i++)
        s[1 + i] = "0123456789abcdef"[(int)(v >> (60 - 4 * i)) & 15];
    s[17] = '\0';
    put(s);
}

static void put_num(int v)
{
    char s[12];
    int i = 11;

    s[i] = '\0';
    do {
        s[--i] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    put(s + i);
}

int main(void)
{
    int i, bad = 0;

    for (i = 0; i < NVEC; i++) {
        const struct vec *v = &vectors[i];
        vbits got = ops[v->op].fn(v->a, v->b);

        if (got != v->r && bad++ < 20) {
            put("FAIL ");
            put(ops[v->op].name);
            put_hex(v->a);
            put_hex(v->b);
            put(": got");
            put_hex(got);
            put(" want");
            put_hex(v->r);
            put("\n");
        }
    }
    put("math smoke: ");
    put_num(NVEC);
    put(" vectors, ");
    put_num(bad);
    put(" failures\n");
    return bad != 0;
}
