#include "inflate.h"

#include <string.h>

#define MAX_BITS 15

struct bits { const unsigned char *p, *end; unsigned long hold; int n, bad; };

static unsigned need(struct bits *b, int n)     /* the next n <= 16 bits, not taken yet */
{
    while (b->n < n) {
        unsigned long c = 0;
        if (b->p < b->end) c = *b->p;
        else if (b->p > b->end + 3) b->bad = 1;     /* well past the end */
        b->p++;
        b->hold |= c << b->n;
        b->n += 8;
    }
    return (unsigned)(b->hold & ((1ul << n) - 1));
}

static void drop(struct bits *b, int n)
{
    b->hold = (b->hold & 0xfffffffful) >> n;
    b->n -= n;
}

static unsigned take(struct bits *b, int n)
{
    unsigned v = need(b, n);
    drop(b, n);
    return v;
}

/* A code: the first FAST bits index a table; longer ones are found by counting (canonical codes
 * of one length are consecutive numbers). */
#define FAST 9
struct code {
    unsigned short fast[1 << FAST];     /* length << 12 | symbol does not fit 288: length in the low 4 bits */
    unsigned short count[MAX_BITS + 1], symbol[288];
};

static int build(struct code *c, const unsigned char *len, int n)
{
    int i, l, left = 1, code = 0, at = 0;
    unsigned short from[MAX_BITS + 2];

    memset(c, 0, sizeof *c);
    for (i = 0; i < n; i++) c->count[len[i]]++;
    c->count[0] = 0;
    from[1] = 0;
    for (l = 1; l <= MAX_BITS; l++) {
        left = left * 2 - c->count[l];
        if (left < 0) return -1;                    /* more codes than there can be */
        from[l + 1] = (unsigned short)(from[l] + c->count[l]);
    }
    for (i = 0; i < n; i++)
        if (len[i]) c->symbol[from[len[i]]++] = (unsigned short)i;
    for (l = 1; l <= FAST; l++) {
        int k;
        for (k = 0; k < c->count[l]; k++, code++, at++) {
            int turned = 0, b;
            for (b = 0; b < l; b++) turned |= (code >> b & 1) << (l - 1 - b);
            for (; turned < 1 << FAST; turned += 1 << l) c->fast[turned] = (unsigned short)(c->symbol[at] << 4 | l);
        }
        code <<= 1;
    }
    return 0;
}

static int decode(struct bits *b, const struct code *c)
{
    unsigned v = need(b, MAX_BITS), e = c->fast[v & ((1 << FAST) - 1)];
    int l, code = 0, first = 0, index = 0;
    if (e) {
        drop(b, (int)(e & 15));
        return (int)(e >> 4);
    }
    for (l = 1; l <= MAX_BITS; l++) {
        code |= (int)(v >> (l - 1) & 1);
        if (code - first < c->count[l]) {
            drop(b, l);
            return c->symbol[index + code - first];
        }
        index += c->count[l];
        first = (first + c->count[l]) << 1;
        code <<= 1;
    }
    return -1;
}

static int read_codes(struct bits *b, struct code *lit, struct code *dist)
{
    static const unsigned char order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    unsigned char len[320];
    int nlit = (int)take(b, 5) + 257, ndist = (int)take(b, 5) + 1, ncode = (int)take(b, 4) + 4, i;

    memset(len, 0, sizeof len);
    for (i = 0; i < ncode; i++) len[order[i]] = (unsigned char)take(b, 3);
    if (build(lit, len, 19) < 0) return -1;
    for (i = 0; i < nlit + ndist;) {
        int s = decode(b, lit), times = 1, v = s;
        if (s < 0 || b->bad) return -1;
        if (s == 16) {
            if (!i) return -1;
            v = len[i - 1];
            times = 3 + (int)take(b, 2);
        } else if (s == 17) {
            v = 0;
            times = 3 + (int)take(b, 3);
        } else if (s == 18) {
            v = 0;
            times = 11 + (int)take(b, 7);
        }
        if (i + times > nlit + ndist) return -1;
        while (times--) len[i++] = (unsigned char)v;
    }
    if (!len[256]) return -1;
    if (build(dist, len + nlit, ndist) < 0) return -1;
    return build(lit, len, nlit);
}

long inflate_zlib(const unsigned char *in, long n, unsigned char *out, long size)
{
    static struct code lit, dist;       /* big for our stacks */
    static const unsigned short lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99,
                                              115, 131, 163, 195, 227, 258 };
    static const unsigned char lextra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static const unsigned short dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025,
                                              1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    struct bits b;
    long at = 0;
    unsigned s1 = 1, s2 = 0;
    int last, i;

    if (n < 6 || (in[0] & 15) != 8 || (in[0] * 256 + in[1]) % 31 || (in[1] & 32)) return -1;
    memset(&b, 0, sizeof b);
    b.p = in + 2;
    b.end = in + n;
    do {
        int type;
        last = (int)take(&b, 1);
        type = (int)take(&b, 2);
        if (type == 0) {
            long len;
            drop(&b, b.n & 7);
            len = (long)take(&b, 16);
            if (take(&b, 16) != (~(unsigned)len & 0xffff)) return -1;
            while (b.n && len) {        /* what the bit reader holds already */
                if (at == size) return -1;
                out[at++] = (unsigned char)take(&b, 8);
                len--;
            }
            if (b.p > b.end || len > b.end - b.p || len > size - at) return -1;
            memcpy(out + at, b.p, (size_t)len);
            at += len;
            b.p += len;
            continue;
        }
        if (type == 3) return -1;
        if (type == 1) {
            unsigned char len[288];
            for (i = 0; i < 288; i++) len[i] = (unsigned char)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
            build(&lit, len, 288);
            memset(len, 5, 30);
            build(&dist, len, 30);
        } else if (read_codes(&b, &lit, &dist) < 0) {
            return -1;
        }
        for (;;) {
            int s = decode(&b, &lit), len, d;
            long back;
            if (s < 0 || b.bad) return -1;
            if (s < 256) {
                if (at == size) return -1;
                out[at++] = (unsigned char)s;
                continue;
            }
            if (s == 256) break;
            s -= 257;
            if (s >= 29) return -1;
            len = lbase[s] + (int)take(&b, lextra[s]);
            d = decode(&b, &dist);
            if (d < 0 || d >= 30) return -1;
            back = dbase[d] + (long)take(&b, d < 2 ? 0 : d / 2 - 1);
            if (back > at || len > size - at) return -1;
            for (; len--; at++) out[at] = out[at - back];
        }
    } while (!last);
    drop(&b, b.n & 7);
    for (i = 0; i < at;) {              /* Adler-32 */
        long stop = at - i < 3800 ? at : i + 3800;
        for (; i < stop; i++) s2 += s1 += out[i];
        s1 %= 65521;
        s2 %= 65521;
    }
    {
        unsigned long want = 0, have = (unsigned long)s2 << 16 | s1;
        for (i = 0; i < 4; i++) want = want << 8 | take(&b, 8);
        if (b.bad || want != have) return -1;
    }
    return at;
}
