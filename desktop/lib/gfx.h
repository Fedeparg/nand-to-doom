/* Drawing on 32-bit surfaces: the screen, a window's buffer, an image. */
#ifndef GFX_H
#define GFX_H

#include <stddef.h>
#include <stdint.h>

typedef uint32_t color;                 /* 0x00RRGGBB */
#define RGB(r, g, b) ((color)((uint32_t)(r) << 16 | (uint32_t)(g) << 8 | (uint32_t)(b)))

struct rect { int x, y, w, h; };

static inline struct rect rect_make(int x, int y, int w, int h)
{
    struct rect r;
    r.x = x;
    r.y = y;
    r.w = w;
    r.h = h;
    return r;
}
static inline int rect_empty(struct rect r) { return r.w <= 0 || r.h <= 0; }
static inline int rect_has(struct rect r, int x, int y)
{
    return x >= r.x && y >= r.y && x - r.x < r.w && y - r.y < r.h;
}
struct rect rect_and(struct rect a, struct rect b);     /* may be empty */
struct rect rect_or(struct rect a, struct rect b);      /* smallest that holds both */

struct surf {
    color *px;
    int w, h;
    int stride;                         /* in pixels */
    struct rect clip;                   /* nothing is drawn outside; always inside the surface */
};

void surf_init(struct surf *s, color *px, int w, int h, int stride);
struct rect surf_clip(struct surf *s, struct rect r);   /* narrows the clip, returns the old one */

void gfx_fill(struct surf *s, struct rect r, color c);
void gfx_frame(struct surf *s, struct rect r, color c); /* one pixel wide, inside r */
void gfx_line(struct surf *s, int x0, int y0, int x1, int y1, color c);
void gfx_blit(struct surf *d, int x, int y, const struct surf *src, struct rect from);
void gfx_scale(struct surf *d, struct rect to, const struct surf *src);     /* nearest pixel */
void gfx_scroll(struct surf *s, struct rect r, int dy); /* moves the contents of r; the uncovered part keeps junk */
color gfx_mix(color a, color b, int k);                 /* k of 0..256: how much of b */

/* ---- fonts (font.c) ---- */

struct font {
    int height, ascent;                 /* line height; rows above the baseline, its own included */
    int fixed;                          /* width of every glyph, or 0 */
    struct glyph {
        const unsigned char *px;        /* width * height darknesses of 0..15; NULL: not there */
        int width;
    } *low, *other;                     /* U+0000..017F; the rest, sorted */
    unsigned short *codes;              /* of other */
    int nother;
    unsigned char *pixels;
};

struct font *font_load(const char *file);               /* NULL and errno */
/* The usual ones, loaded when first asked for; never NULL (exits with a message). */
enum { F_MONO, F_MONO_BOLD, F_SMALL, F_SMALL_BOLD, F_TEXT, F_BOLD, F_ITALIC, F_BOLD_ITALIC, F_H3, F_H2, F_H1, F_20, F_24, F_32, F_COUNT };
struct font *font_get(int which);

const struct glyph *font_glyph(const struct font *f, unsigned code);
int font_width(const struct font *f, const char *utf8, int len);    /* len < 0: to the end */
/* How many bytes of the text fit in max pixels. */
int font_fit(const struct font *f, const char *utf8, int len, int max);
/* Draws and returns the x after the text. y is the top of the line. */
int gfx_text(struct surf *s, const struct font *f, int x, int y, const char *utf8, int len, color fg);
/* Same on a known background, which it paints: faster. */
int gfx_text_on(struct surf *s, const struct font *f, int x, int y, const char *utf8, int len, color fg, color bg);
void gfx_glyph_on(struct surf *s, const struct glyph *g, int height, int x, int y, color fg, color bg);

/* ---- UTF-8 (utf8.c) ---- */

/* Next character of s (at most len bytes, len > 0); bad bytes come out as U+FFFD, one by one. */
unsigned utf8_next(const char *s, int len, int *used);
int utf8_put(char *out, unsigned code);                 /* returns 1..4 */
int utf8_prev(const char *s, int at);                   /* start of the character that ends before at */

#endif
