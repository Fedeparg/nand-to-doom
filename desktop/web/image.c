/* Pictures: PNG (W3C recommendation, second edition), BMP, GIF89a. */
#include "image.h"

#include <stdlib.h>
#include <string.h>

#include "inflate.h"

#define MAX_PIXELS (4096L * 2048)

static unsigned long be32(const unsigned char *p) { return (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }
static unsigned le16(const unsigned char *p) { return p[0] | (unsigned)p[1] << 8; }
static unsigned long le32(const unsigned char *p) { return le16(p) | (unsigned long)le16(p + 2) << 16; }

static color *pixels(long w, long h)
{
    if (w < 1 || h < 1 || w > 16384 || h > 16384 || w * h > MAX_PIXELS) return NULL;
    return malloc((size_t)w * (size_t)h * sizeof(color));
}

/* ---- PNG ---- */

struct png {
    int w, h, depth, kind, bpp;         /* bpp: bits per pixel */
    color palette[256];
    unsigned char alpha[256];           /* of the palette */
    int key[3];                         /* the transparent colour, or -1 */
    color bg;
};

static color blend(color bg, color c, int a) { return a >= 255 ? c : gfx_mix(bg, c, a + (a >> 7)); }

/* Unfilters rows of a picture (or of one pass) and puts them at x0 + i * dx, y0 + j * dy. */
static const unsigned char *png_pass(const struct png *p, unsigned char *in, const unsigned char *end, struct image *out, int x0,
                                     int y0, int dx, int dy)
{
    int w = (p->w - x0 + dx - 1) / dx, h = (p->h - y0 + dy - 1) / dy, x, y;
    long stride = ((long)w * p->bpp + 7) / 8, i;
    int back = p->bpp < 8 ? 1 : p->bpp / 8;
    unsigned char *prev = NULL;

    if (w <= 0 || h <= 0) return in;
    for (y = 0; y < h; y++) {
        int filter;
        color *to = out->px + (long)(y0 + y * dy) * p->w + x0;
        if (end - in < stride + 1) return NULL;
        filter = *in++;
        for (i = 0; i < stride; i++) {
            int a = i >= back ? in[i - back] : 0, b = prev ? prev[i] : 0, c = prev && i >= back ? prev[i - back] : 0, v = 0;
            if (filter == 1) v = a;
            else if (filter == 2) v = b;
            else if (filter == 3) v = (a + b) / 2;
            else if (filter == 4) {
                int pa = abs(b - c), pb = abs(a - c), pc = abs(a + b - 2 * c);
                v = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            } else if (filter) return NULL;
            in[i] = (unsigned char)(in[i] + v);
        }
        for (x = 0; x < w; x++, to += dx) {
            const unsigned char *s = in + (long)x * p->bpp / 8;
            int wide = p->depth == 16 ? 2 : 1, v;
            switch (p->kind) {
            case 0:
                if (p->depth >= 8) {
                    v = *s;
                    if (p->key[0] == (wide == 2 ? s[0] << 8 | s[1] : v)) *to = p->bg;
                    else *to = RGB(v, v, v);
                } else {
                    v = *s >> (8 - p->depth - x * p->depth % 8) & ((1 << p->depth) - 1);
                    if (v == p->key[0]) *to = p->bg;
                    else v = v * 255 / ((1 << p->depth) - 1), *to = RGB(v, v, v);
                }
                break;
            case 2:
                *to = RGB(s[0], s[wide], s[2 * wide]);
                if (p->key[0] >= 0 && (wide == 2 ? s[0] << 8 | s[1] : s[0]) == p->key[0] &&
                    (wide == 2 ? s[2] << 8 | s[3] : s[1]) == p->key[1] && (wide == 2 ? s[4] << 8 | s[5] : s[2]) == p->key[2])
                    *to = p->bg;
                break;
            case 3:
                v = p->depth == 8 ? *s : *s >> (8 - p->depth - x * p->depth % 8) & ((1 << p->depth) - 1);
                *to = blend(p->bg, p->palette[v], p->alpha[v]);
                break;
            case 4: *to = blend(p->bg, RGB(s[0], s[0], s[0]), s[wide]); break;
            default: *to = blend(p->bg, RGB(s[0], s[wide], s[2 * wide]), s[3 * wide]); break;
            }
        }
        prev = in;
        in += stride;
    }
    return in;
}

static int png(const unsigned char *in, long n, color bg, struct image *out)
{
    static const unsigned char channels[7] = { 1, 0, 3, 1, 2, 0, 4 };
    static const unsigned char adam[7][4] = { { 0, 0, 8, 8 }, { 4, 0, 8, 8 }, { 0, 4, 4, 8 }, { 2, 0, 4, 4 }, { 0, 2, 2, 4 }, { 1, 0, 2, 2 },
                                              { 0, 1, 1, 2 } };
    struct png p;
    unsigned char *data = NULL, *raw = NULL;
    const unsigned char *end = in + n, *c = in + 8, *q;
    long ndata = 0, size, got;
    int interlaced = 0, i, ok = 0;

    memset(&p, 0, sizeof p);
    memset(p.alpha, 255, sizeof p.alpha);
    p.key[0] = -1;
    p.bg = bg;
    out->px = NULL;
    data = malloc((size_t)n);
    if (!data) return -1;
    while (end - c >= 12) {
        long len = (long)be32(c);
        const unsigned char *b = c + 8;
        if (len < 0 || len > end - c - 12) break;           /* cut short: show what there is */
        if (!memcmp(c + 4, "IHDR", 4) && len >= 13) {
            p.w = (int)be32(b);
            p.h = (int)be32(b + 4);
            p.depth = b[8];
            p.kind = b[9];
            interlaced = b[12];
            if (p.kind > 6 || !channels[p.kind] || b[10] || b[11] || interlaced > 1 || p.w < 1 || p.h < 1) goto out;
            if (p.depth != 1 && p.depth != 2 && p.depth != 4 && p.depth != 8 && p.depth != 16) goto out;
            if (p.depth < 8 && p.kind != 0 && p.kind != 3) goto out;
            if (p.kind == 3 && p.depth == 16) goto out;
            p.bpp = p.depth * channels[p.kind];
        } else if (!memcmp(c + 4, "PLTE", 4)) {
            for (i = 0; i < len / 3 && i < 256; i++) p.palette[i] = RGB(b[3 * i], b[3 * i + 1], b[3 * i + 2]);
        } else if (!memcmp(c + 4, "tRNS", 4)) {
            if (p.kind == 3) memcpy(p.alpha, b, (size_t)(len < 256 ? len : 256));
            else if (p.kind == 0 && len >= 2) p.key[0] = b[0] << 8 | b[1];
            else if (p.kind == 2 && len >= 6) for (i = 0; i < 3; i++) p.key[i] = b[2 * i] << 8 | b[2 * i + 1];
        } else if (!memcmp(c + 4, "IDAT", 4)) {
            memcpy(data + ndata, b, (size_t)len);
            ndata += len;
        } else if (!memcmp(c + 4, "IEND", 4)) {
            break;
        }
        c = b + len + 4;
    }
    if (!p.w || !(out->px = pixels(p.w, p.h))) goto out;
    out->w = p.w;
    out->h = p.h;
    size = (((long)p.w * p.bpp + 7) / 8 + 1) * p.h + (interlaced ? 8L * (p.h + p.w) + 64 : 0);
    raw = malloc((size_t)size);
    if (!raw || (got = inflate_zlib(data, ndata, raw, size)) < 0) goto out;
    if (interlaced) {
        unsigned char *r = raw;
        for (i = 0; i < 7 && r; i++) {
            q = png_pass(&p, r, raw + got, out, adam[i][0], adam[i][1], adam[i][2], adam[i][3]);
            r = q ? raw + (q - raw) : NULL;
        }
        ok = r != NULL;
    } else {
        ok = png_pass(&p, raw, raw + got, out, 0, 0, 1, 1) != NULL;
    }
out:
    free(data);
    free(raw);
    if (ok) return 0;
    free(out->px);
    out->px = NULL;
    return -1;
}

/* ---- BMP, not compressed ---- */

static int bmp(const unsigned char *in, long n, struct image *out)
{
    long offset, w, h, stride, x, y;
    unsigned long head;
    int bits, up = 1;
    const unsigned char *pal;

    if (n < 54) return -1;
    offset = (long)le32(in + 10);
    head = le32(in + 14);
    w = (long)le32(in + 18);
    h = (long)le32(in + 22);
    if (h & 0x80000000l) h = (long)((~(unsigned long)h + 1) & 0xffffffffu), up = 0;
    bits = (int)le16(in + 28);
    if ((le32(in + 30) != 0 && !(le32(in + 30) == 3 && bits == 32)) || (bits != 1 && bits != 4 && bits != 8 && bits != 24 && bits != 32)) return -1;
    if (w < 1 || h < 1 || w > 16384 || h > 16384) return -1;
    stride = (w * bits + 31) / 32 * 4;
    if (offset < 0 || offset > n || stride > (n - offset) / h) return -1;
    if (bits <= 8 && (head > (unsigned long)n - 14 || (4L << bits) > n - 14 - (long)head)) return -1;
    pal = bits <= 8 ? in + 14 + head : NULL;        /* the palette follows the header */
    if (!(out->px = pixels(w, h))) return -1;
    out->w = (int)w;
    out->h = (int)h;
    for (y = 0; y < h; y++) {
        const unsigned char *s = in + offset + (up ? h - 1 - y : y) * stride;
        color *d = out->px + y * w;
        for (x = 0; x < w; x++) {
            if (bits <= 8) {
                const unsigned char *c = pal + 4 * (s[x * bits / 8] >> (8 - bits - x * bits % 8) & ((1 << bits) - 1));
                *d++ = RGB(c[2], c[1], c[0]);
            } else {
                const unsigned char *c = s + x * bits / 8;
                *d++ = RGB(c[2], c[1], c[0]);
            }
        }
    }
    return 0;
}

/* ---- GIF: the first picture ---- */

static int gif(const unsigned char *in, long n, color bg, struct image *out)
{
    static unsigned short prefix[4096];
    static unsigned char suffix[4096], stack[4097];
    const unsigned char *p = in + 13, *end = in + n, *global = NULL, *pal;
    int nglobal = 0, npal, clear = -1, w, h, i;

    if (n < 14) return -1;
    w = (int)le16(in + 6);
    h = (int)le16(in + 8);
    if (in[10] & 0x80) {
        global = p;
        nglobal = 2 << (in[10] & 7);
        p += 3 * nglobal;
    }
    while (p < end && *p != 0x2c) {             /* extensions */
        if (*p != 0x21 || end - p < 3) return -1;
        if (p[1] == 0xf9 && end - p > 7 && (p[3] & 1)) clear = p[6];
        for (p += 2; p < end && *p; p += *p + 1) {}
        p++;
    }
    if (end - p < 11) return -1;
    {
        int x0 = (int)le16(p + 1), y0 = (int)le16(p + 3), iw = (int)le16(p + 5), ih = (int)le16(p + 7), flags = p[9];
        int size, first, next, width, prev = -1, x = 0, y = 0, pass = 0, block = 0, top = 0, nbits = 0, c0 = 0;
        unsigned long hold = 0;
        p += 10;
        pal = global;
        npal = nglobal;
        if (flags & 0x80) {
            pal = p;
            npal = 2 << (flags & 7);
            p += 3 * npal;
        }
        if (end - p < 2 || !pal || iw < 1 || x0 + iw > w || y0 + ih > h || !(out->px = pixels(w, h))) return -1;
        out->w = w;
        out->h = h;
        for (i = 0; i < w * h; i++) out->px[i] = bg;
        size = *p++;
        if (size < 1 || size > 11) size = 8;
        first = 1 << size;
        next = first + 2;
        width = size + 1;
        while (y < ih) {
            int code, c;
            while (nbits < width) {
                if (!block) {
                    if (p >= end || !*p) return 0;      /* cut short: what there is */
                    block = *p++;
                }
                if (p >= end) return 0;
                hold |= (unsigned long)*p++ << nbits;
                nbits += 8;
                block--;
            }
            code = (int)(hold & ((1ul << width) - 1));
            hold >>= width;
            nbits -= width;
            if (code == first) {
                width = size + 1;
                next = first + 2;
                prev = -1;
                continue;
            }
            if (code == first + 1 || code > next || (prev < 0 && code >= first)) return 0;
            c = code;
            if (code == next && prev >= 0) stack[top++] = (unsigned char)c0, c = prev;
            else if (code >= next) return 0;
            while (c >= first + 2 && top < 4096) {
                stack[top++] = suffix[c];
                c = prefix[c];
            }
            c0 = c;
            stack[top++] = (unsigned char)c;
            if (prev >= 0 && next < 4096) {
                prefix[next] = (unsigned short)prev;
                suffix[next] = (unsigned char)c0;
                next++;
                if (next == 1 << width && width < 12) width++;
            }
            prev = code;
            while (top && y < ih) {
                int v = stack[--top];
                if (v != clear && v < npal) out->px[(long)(y0 + y) * w + x0 + x] = RGB(pal[3 * v], pal[3 * v + 1], pal[3 * v + 2]);
                if (++x < iw) continue;
                x = 0;
                if (!(flags & 0x40)) {
                    y++;
                } else {                        /* four passes */
                    static const unsigned char step[4] = { 8, 8, 4, 2 }, from[4] = { 0, 4, 2, 1 };
                    y += step[pass];
                    while (y >= ih && pass < 3) y = from[++pass];
                }
            }
            top = 0;
        }
    }
    return 0;
}

int image_decode(const unsigned char *in, long n, color background, struct image *out)
{
    memset(out, 0, sizeof *out);
    if (n > 8 && !memcmp(in, "\211PNG\r\n\032\n", 8)) return png(in, n, background, out);
    if (n > 2 && in[0] == 'B' && in[1] == 'M') return bmp(in, n, out);
    if (n > 6 && !memcmp(in, "GIF8", 4)) return gif(in, n, background, out);
    return -1;
}
