/* Rectangles, fills, copies. The inner loops are unrolled by hand: they are
 * where a window system without hardware help spends its time. */
#include "gfx.h"

#include <string.h>

static int min(int a, int b) { return a < b ? a : b; }
static int max(int a, int b) { return a > b ? a : b; }

struct rect rect_and(struct rect a, struct rect b)
{
    int x = max(a.x, b.x), y = max(a.y, b.y);
    return rect_make(x, y, min(a.x + a.w, b.x + b.w) - x, min(a.y + a.h, b.y + b.h) - y);
}

struct rect rect_or(struct rect a, struct rect b)
{
    int x, y;
    if (rect_empty(a)) return b;
    if (rect_empty(b)) return a;
    x = min(a.x, b.x);
    y = min(a.y, b.y);
    return rect_make(x, y, max(a.x + a.w, b.x + b.w) - x, max(a.y + a.h, b.y + b.h) - y);
}

void surf_init(struct surf *s, color *px, int w, int h, int stride)
{
    s->px = px;
    s->w = w;
    s->h = h;
    s->stride = stride;
    s->clip = rect_make(0, 0, w, h);
}

struct rect surf_clip(struct surf *s, struct rect r)
{
    struct rect old = s->clip;
    s->clip = rect_and(old, r);
    if (rect_empty(s->clip)) s->clip.w = s->clip.h = 0;
    return old;
}

static void fill_span(color *p, int n, color c)
{
    color *end = p + (n & ~7);
    for (; p != end; p += 8) {
        p[0] = c;
        p[1] = c;
        p[2] = c;
        p[3] = c;
        p[4] = c;
        p[5] = c;
        p[6] = c;
        p[7] = c;
    }
    for (n &= 7; n > 0; n--) *p++ = c;
}

static void copy_span(color *d, const color *s, int n)
{
    const color *end = s + (n & ~7);
    for (; s != end; s += 8, d += 8) {
        color a0 = s[0], a1 = s[1], a2 = s[2], a3 = s[3];
        color a4 = s[4], a5 = s[5], a6 = s[6], a7 = s[7];
        d[0] = a0;
        d[1] = a1;
        d[2] = a2;
        d[3] = a3;
        d[4] = a4;
        d[5] = a5;
        d[6] = a6;
        d[7] = a7;
    }
    for (n &= 7; n > 0; n--) *d++ = *s++;
}

void gfx_fill(struct surf *s, struct rect r, color c)
{
    color *p;
    r = rect_and(r, s->clip);
    if (rect_empty(r)) return;
    for (p = s->px + r.y * s->stride + r.x; r.h > 0; r.h--, p += s->stride) fill_span(p, r.w, c);
}

void gfx_frame(struct surf *s, struct rect r, color c)
{
    gfx_fill(s, rect_make(r.x, r.y, r.w, 1), c);
    gfx_fill(s, rect_make(r.x, r.y + r.h - 1, r.w, 1), c);
    gfx_fill(s, rect_make(r.x, r.y, 1, r.h), c);
    gfx_fill(s, rect_make(r.x + r.w - 1, r.y, 1, r.h), c);
}

void gfx_line(struct surf *s, int x0, int y0, int x1, int y1, color c)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;

    for (;;) {
        int e = 2 * err;
        if (rect_has(s->clip, x0, y0)) s->px[y0 * s->stride + x0] = c;
        if (x0 == x1 && y0 == y1) return;
        if (e >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void gfx_blit(struct surf *d, int x, int y, const struct surf *src, struct rect from)
{
    struct rect f = rect_and(from, rect_make(0, 0, src->w, src->h)), r;
    const color *sp;
    color *dp;

    r = rect_and(rect_make(x + f.x - from.x, y + f.y - from.y, f.w, f.h), d->clip);
    if (rect_empty(f) || rect_empty(r)) return;
    sp = src->px + (from.y + r.y - y) * src->stride + from.x + r.x - x;
    dp = d->px + r.y * d->stride + r.x;
    for (; r.h > 0; r.h--, sp += src->stride, dp += d->stride) copy_span(dp, sp, r.w);
}

void gfx_scale(struct surf *d, struct rect to, const struct surf *src)
{
    struct rect r = rect_and(to, d->clip);
    uint32_t sx, sy, x, y;
    int i;

    if (rect_empty(r) || src->w <= 0 || src->h <= 0) return;
    sx = ((uint32_t)src->w << 16) / (uint32_t)to.w;     /* 16.16: sources up to 65535 wide */
    sy = ((uint32_t)src->h << 16) / (uint32_t)to.h;
    y = (uint32_t)(r.y - to.y) * sy + sy / 2;
    for (; r.h > 0; r.h--, r.y++, y += sy) {
        const color *sp = src->px + (int)(y >> 16) * src->stride;
        color *dp = d->px + r.y * d->stride + r.x;
        x = (uint32_t)(r.x - to.x) * sx + sx / 2;
        for (i = 0; i < r.w; i++, x += sx) dp[i] = sp[x >> 16];
    }
}

void gfx_scroll(struct surf *s, struct rect r, int dy)
{
    int n, i;
    r = rect_and(r, s->clip);
    n = r.h - (dy < 0 ? -dy : dy);
    if (rect_empty(r) || n <= 0) return;
    for (i = 0; i < n; i++) {
        int from = dy < 0 ? r.y - dy + i : r.y + n - 1 - i, to = from + dy;
        copy_span(s->px + to * s->stride + r.x, s->px + from * s->stride + r.x, r.w);
    }
}

color gfx_mix(color a, color b, int k)
{
    uint32_t j = 256u - (uint32_t)k, rb, g;
    rb = ((a & 0xff00ff) * j + (b & 0xff00ff) * (uint32_t)k) >> 8 & 0xff00ff;
    g = ((a & 0x00ff00) * j + (b & 0x00ff00) * (uint32_t)k) >> 8 & 0x00ff00;
    return rb | g;
}
