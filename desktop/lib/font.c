/* Bitmap fonts made by desktop/font/mkfont.c.
 *
 * File: "N2DF", height, ascent, u16 count; then per glyph u16 code, width and
 * width * height darknesses of 4 bits, two per byte, low half first. */
#include "gfx.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOW 0x180

static unsigned char *read_file(const char *path, long *size)
{
    FILE *f = fopen(path, "rb");
    unsigned char *p = NULL;
    long n;

    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 8 && fseek(f, 0, SEEK_SET) == 0) {
        p = malloc((size_t)n);
        if (p && fread(p, 1, (size_t)n, f) != (size_t)n) {
            free(p);
            p = NULL;
        }
        *size = n;
    }
    fclose(f);
    return p;
}

struct font *font_load(const char *path)
{
    long size = 0, at, total = 0;
    unsigned char *d = read_file(path, &size), *out;
    struct font *f = calloc(1, sizeof *f);
    int i, count, k;

    if (!d || !f || memcmp(d, "N2DF", 4)) goto bad;
    f->height = d[4];
    f->ascent = d[5];
    count = d[6] | d[7] << 8;
    for (i = 0, at = 8; i < count; i++) {
        if (at + 3 > size) goto bad;
        total += d[at + 2] * f->height;
        at += 3 + (d[at + 2] * f->height + 1) / 2;
    }
    if (at > size || f->height == 0) goto bad;
    f->low = calloc(LOW, sizeof *f->low);
    f->other = calloc((size_t)count + 1, sizeof *f->other);
    f->codes = calloc((size_t)count + 1, sizeof *f->codes);
    f->pixels = out = malloc((size_t)total + 1);
    if (!f->low || !f->other || !f->codes || !out) goto bad;
    for (i = 0, at = 8; i < count; i++) {
        unsigned code = (unsigned)(d[at] | d[at + 1] << 8);
        int n = d[at + 2] * f->height;
        struct glyph *g;
        if (code < LOW) {
            g = &f->low[code];
        } else {                                /* keep the others sorted */
            for (k = f->nother++; k > 0 && f->codes[k - 1] > code; k--) {
                f->codes[k] = f->codes[k - 1];
                f->other[k] = f->other[k - 1];
            }
            f->codes[k] = (unsigned short)code;
            g = &f->other[k];
        }
        g->width = d[at + 2];
        g->px = out;
        at += 3;
        for (k = 0; k < n; k++) *out++ = k & 1 ? d[at + k / 2] >> 4 : d[at + k / 2] & 15;
        at += (n + 1) / 2;
    }
    if (f->low['i'].px && f->low['i'].width == f->low['W'].width) f->fixed = f->low['i'].width;
    free(d);
    return f;
bad:
    if (f) {
        free(f->low);
        free(f->other);
        free(f->codes);
        free(f->pixels);
    }
    free(f);
    free(d);
    if (!errno) errno = EINVAL;
    return NULL;
}

struct font *font_get(int which)
{
    static const char *const names[F_COUNT] = {
        "mono16", "mono16b", "sans14", "sans14b", "sans16", "sans16b", "sans16i", "sans16bi",
        "sans20b", "sans24b", "sans32b", "sans20", "sans24", "sans32"
    };
    static struct font *loaded[F_COUNT];
    char path[256];
    const char *dir = getenv("N2D_FONTS");

    if (!loaded[which]) {
        if (!dir) dir = "/usr/share/fonts";
        errno = 0;
        snprintf(path, sizeof path, "%s/%s.nf", dir, names[which]);
        loaded[which] = font_load(path);
        if (!loaded[which]) {
            fprintf(stderr, "cannot load the font %s: %s\n", path, strerror(errno));
            exit(1);
        }
    }
    return loaded[which];
}

const struct glyph *font_glyph(const struct font *f, unsigned code)
{
    int a = 0, b = f->nother;
    if (code < LOW) {
        if (f->low[code].px) return &f->low[code];
    } else {
        while (a < b) {
            int m = (a + b) / 2;
            if (f->codes[m] < code) a = m + 1;
            else b = m;
        }
        if (a < f->nother && f->codes[a] == code) return &f->other[a];
    }
    return code == 0xfffd ? &f->low[' '] : font_glyph(f, 0xfffd);
}

int font_width(const struct font *f, const char *s, int len)
{
    int w = 0, used;
    if (len < 0) len = (int)strlen(s);
    for (; len > 0; s += used, len -= used) w += font_glyph(f, utf8_next(s, len, &used))->width;
    return w;
}

int font_fit(const struct font *f, const char *s, int len, int max)
{
    int at = 0, w = 0, used;
    if (len < 0) len = (int)strlen(s);
    while (at < len) {
        w += font_glyph(f, utf8_next(s + at, len - at, &used))->width;
        if (w > max) break;
        at += used;
    }
    return at;
}

/* The 16 colours between a background and a foreground; the last pair is kept,
 * since text comes in runs of one colour. */
static const color *ramp(color fg, color bg)
{
    static color table[16], tfg, tbg;
    static int valid;
    int i;
    if (!valid || tfg != fg || tbg != bg) {
        for (i = 0; i < 16; i++) table[i] = gfx_mix(bg, fg, (i * 256 + 7) / 15);
        tfg = fg;
        tbg = bg;
        valid = 1;
    }
    return table;
}

void gfx_glyph_on(struct surf *s, const struct glyph *g, int height, int x, int y, color fg, color bg)
{
    struct rect r = rect_and(rect_make(x, y, g->width, height), s->clip);
    const color *t = ramp(fg, bg);
    const unsigned char *a;
    color *d;
    int skip, i;

    if (rect_empty(r)) return;
    a = g->px + (r.y - y) * g->width + r.x - x;
    d = s->px + r.y * s->stride + r.x;
    if (r.w == 8 && g->width == 8) {
        for (; r.h > 0; r.h--, a += 8, d += s->stride) {
            d[0] = t[a[0]];
            d[1] = t[a[1]];
            d[2] = t[a[2]];
            d[3] = t[a[3]];
            d[4] = t[a[4]];
            d[5] = t[a[5]];
            d[6] = t[a[6]];
            d[7] = t[a[7]];
        }
        return;
    }
    skip = g->width - r.w;
    for (; r.h > 0; r.h--, a += skip, d += s->stride)
        for (i = 0; i < r.w; i++) d[i] = t[*a++];
}

int gfx_text_on(struct surf *s, const struct font *f, int x, int y, const char *p, int len, color fg, color bg)
{
    int used;
    if (len < 0) len = (int)strlen(p);
    for (; len > 0; p += used, len -= used) {
        const struct glyph *g = font_glyph(f, utf8_next(p, len, &used));
        gfx_glyph_on(s, g, f->height, x, y, fg, bg);
        x += g->width;
    }
    return x;
}

int gfx_text(struct surf *s, const struct font *f, int x, int y, const char *p, int len, color fg)
{
    int used;
    if (len < 0) len = (int)strlen(p);
    for (; len > 0; p += used, len -= used) {
        const struct glyph *g = font_glyph(f, utf8_next(p, len, &used));
        struct rect r = rect_and(rect_make(x, y, g->width, f->height), s->clip);
        if (!rect_empty(r)) {
            const unsigned char *a = g->px + (r.y - y) * g->width + r.x - x;
            color *d = s->px + r.y * s->stride + r.x;
            int i;
            for (; r.h > 0; r.h--, a += g->width, d += s->stride)
                for (i = 0; i < r.w; i++) {
                    int v = a[i];
                    if (v == 15) d[i] = fg;
                    else if (v) d[i] = gfx_mix(d[i], fg, (v * 256 + 7) / 15);
                }
        }
        x += g->width;
    }
    return x;
}
