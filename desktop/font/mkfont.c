/* mkfont: turns the strokes of glyphs.txt into the bitmap fonts of the desktop.
 *
 *   mkfont GLYPHS OUTDIR
 *
 * A pixel is as dark as the pen covers it: coverage is taken from the distance
 * between the pixel's centre and the nearest stroke. Whole design coordinates
 * are moved to whole pixels at every size ("fitting"), which keeps stems and
 * bars sharp. Output format: see desktop/lib/font.c. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXGLYPH 512
#define MAXSEG 4096
#define TOP 12                  /* design rows above the baseline, accents on capitals included */
#define BOTTOM 3                /* rows below */

struct glyph {
    char name[16];
    int code;                   /* -1 for parts */
    double width;
    char *path;
    char *mono_path;            /* NULL: same */
    double mono_width;
    char base[16], accent[16];  /* composed letters */
};

static struct glyph glyphs[MAXGLYPH];
static int nglyphs;

struct seg { double x0, y0, x1, y1; };
static struct seg segs[MAXSEG];
static int nsegs;

static const struct face {
    const char *file;
    double scale;
    int mono, bold, italic, gap;
} faces[] = {
    { "mono16.nf", 1.0, 1, 0, 0, 0 },
    { "mono16b.nf", 1.0, 1, 1, 0, 0 },
    { "sans14.nf", 0.86, 0, 0, 0, 1 },
    { "sans14b.nf", 0.86, 0, 1, 0, 1 },
    { "sans16.nf", 1.0, 0, 0, 0, 1 },
    { "sans16b.nf", 1.0, 0, 1, 0, 1 },
    { "sans16i.nf", 1.0, 0, 0, 1, 1 },
    { "sans16bi.nf", 1.0, 0, 1, 1, 1 },
    { "sans20b.nf", 1.22, 0, 1, 0, 1 },
    { "sans24b.nf", 1.5, 0, 1, 0, 1 },
    { "sans32b.nf", 2.0, 0, 1, 0, 2 },
    { "sans20.nf", 1.22, 0, 0, 0, 1 },
    { "sans24.nf", 1.5, 0, 0, 0, 2 },
    { "sans32.nf", 2.0, 0, 0, 0, 3 }
};
static const struct face *face;

static void die(const char *what, const char *arg)
{
    fprintf(stderr, "mkfont: %s: %s\n", what, arg);
    exit(1);
}

/* ---- reading ---- */

static int decode(const char *s, int *len)
{
    const unsigned char *p = (const unsigned char *)s;
    if (p[0] < 0x80) { *len = 1; return p[0]; }
    if (p[0] < 0xe0) { *len = 2; return (p[0] & 31) << 6 | (p[1] & 63); }
    *len = 3;
    return (p[0] & 15) << 12 | (p[1] & 63) << 6 | (p[2] & 63);
}

static int name_code(const char *name)
{
    int len, c;
    if (!strncmp(name, "U+", 2)) return (int)strtol(name + 2, NULL, 16);
    c = decode(name, &len);
    return (int)strlen(name) == len ? c : -1;
}

static struct glyph *find(const char *name)
{
    int i;
    for (i = 0; i < nglyphs; i++)
        if (!strcmp(glyphs[i].name, name)) return &glyphs[i];
    return NULL;
}

static char *copy(const char *s)
{
    char *d = malloc(strlen(s) + 1);
    if (!d) die("no memory", s);
    return strcpy(d, s);
}

static char *word(char **p)
{
    char *w;
    while (**p == ' ') (*p)++;
    w = *p;
    while (**p && **p != ' ') (*p)++;
    if (**p) *(*p)++ = 0;
    return w;
}

static void read_glyphs(const char *file)
{
    static char line[2048];
    FILE *f = fopen(file, "r");

    if (!f) die("cannot open", file);
    while (fgets(line, sizeof line, f)) {
        char *p = line, *name, *w;
        struct glyph *g;
        int mono = 0;

        line[strcspn(line, "\r\n")] = 0;
        if (!line[0] || (line[0] == '#' && !(line[1] == ' ' && line[2] >= '0' && line[2] <= '9'))) continue;
        name = word(&p);
        if (!strcmp(name, "mono:")) {
            mono = 1;
            name = word(&p);
        }
        g = find(name);
        if (!g) {
            if (nglyphs == MAXGLYPH || strlen(name) >= sizeof g->name) die("too many glyphs or long name", name);
            g = &glyphs[nglyphs++];
            strcpy(g->name, name);
            g->code = name_code(name);
        }
        w = word(&p);
        if (!strcmp(w, "=")) {
            strcpy(g->base, word(&p));
            word(&p);
            strcpy(g->accent, word(&p));
        } else if (mono) {
            g->mono_width = atof(w);
            g->mono_path = copy(p);
        } else {
            g->width = atof(w);
            g->path = copy(p);
        }
    }
    fclose(f);
}

/* ---- outlines ---- */

/* Transformation in force: design units to design units, then fitted to pixels. */
struct tf { double sx, sy, dx, dy; int exact; };

static double fit(double v, int exact)
{
    double s = face->scale, lo = floor(v), a, b;
    if (exact) return v * s;
    a = floor(lo * s + 0.5);
    b = floor((lo + 1) * s + 0.5);
    return a + (b - a) * (v - lo);
}

static double pen_x, pen_y;

static void line_to(const struct tf *t, double x, double y)
{
    double nx = fit(x * t->sx + t->dx, t->exact), ny = fit(y * t->sy + t->dy, t->exact);
    if (nsegs == MAXSEG) die("too many segments", "");
    segs[nsegs].x0 = pen_x;
    segs[nsegs].y0 = pen_y;
    segs[nsegs].x1 = nx;
    segs[nsegs++].y1 = ny;
    pen_x = nx;
    pen_y = ny;
}

static void move_to(const struct tf *t, double x, double y)
{
    pen_x = fit(x * t->sx + t->dx, t->exact);
    pen_y = fit(y * t->sy + t->dy, t->exact);
}

static double number(const char **p)
{
    char *end;
    double v = strtod(*p, &end);
    if (end == *p) die("bad path at", *p);
    *p = end;
    if (**p == ',' || **p == ' ') (*p)++;
    return v;
}

static void outline(const struct glyph *g, const struct tf *t)
{
    const char *p = face->mono && g->mono_path ? g->mono_path : g->path;
    double x = 0, y = 0;

    if (!p) die("no strokes", g->name);
    while (*p) {
        char c = *p++;
        if (c == ' ') continue;
        if (c == '&') {
            char name[16];
            int n = 0;
            struct tf u;
            const struct glyph *r;
            while (*p && *p != ':' && n < 15) name[n++] = *p++;
            name[n] = 0;
            p++;
            r = find(name);
            if (!r) die("unknown part", name);
            u.sx = number(&p) * t->sx;
            u.sy = number(&p) * t->sy;
            u.dx = number(&p) * t->sx + t->dx;
            u.dy = number(&p) * t->sy + t->dy;
            u.exact = 1;
            outline(r, &u);
        } else if (c == 'Q') {
            double cx = number(&p), cy = number(&p), ex = number(&p), ey = number(&p);
            int i;
            for (i = 1; i <= 16; i++) {
                double k = i / 16.0, m = 1 - k;
                line_to(t, m * m * x + 2 * m * k * cx + k * k * ex, m * m * y + 2 * m * k * cy + k * k * ey);
            }
            x = ex;
            y = ey;
        } else {
            x = number(&p);
            y = number(&p);
            if (c == 'M') move_to(t, x, y);
            else if (c == 'L') line_to(t, x, y);
            else if (c == 'D') {
                move_to(t, x, y);
                line_to(t, x, y);
            } else die("unknown command in", g->name);
        }
    }
}

/* The pixels of a row that may be within reach of each segment, as [from, to): the
 * others are out of the stroke without computing a distance, and most pairs of a
 * pixel and a segment are. It counts where floating point is software. The point
 * asked about in column x is (x - off, y). */
static struct { int from, to; } span[MAXSEG];

static void spans(double off, double y, double reach)
{
    int k;
    for (k = 0; k < nsegs; k++) {
        const struct seg *s = &segs[k];
        double lo = s->y0 < s->y1 ? s->y0 : s->y1, hi = s->y0 < s->y1 ? s->y1 : s->y0;
        span[k].from = span[k].to = 0;
        if (y < lo - reach || y > hi + reach) continue;
        lo = s->x0 < s->x1 ? s->x0 : s->x1;
        hi = s->x0 < s->x1 ? s->x1 : s->x0;
        span[k].from = (int)floor(lo - reach + off);
        span[k].to = (int)floor(hi + reach + off) + 2;
    }
}

static double distance(const struct seg *s, double x, double y)
{
    double dx = s->x1 - s->x0, dy = s->y1 - s->y0, len = dx * dx + dy * dy, k = 0;
    if (len > 0) k = ((x - s->x0) * dx + (y - s->y0) * dy) / len;
    if (k < 0) k = 0;
    if (k > 1) k = 1;
    dx = s->x0 + k * dx - x;
    dy = s->y0 + k * dy - y;
    return sqrt(dx * dx + dy * dy);
}

/* ---- writing ---- */

static void put(FILE *f, int v, int bytes)
{
    while (bytes--) {
        fputc(v & 255, f);
        v >>= 8;
    }
}

static int px(double v) { return (int)floor(v * face->scale + 0.5); }

static double width_of(const struct glyph *g)
{
    if (g->base[0]) return width_of(find(g->base));
    return face->mono && g->mono_path ? g->mono_width : g->width;
}

/* Box drawing and blocks fill the whole cell so that neighbours join. */
static int box(int code, int x, int y, int w, int h)
{
    int l = 0, r = 0, u = 0, d = 0, mx = w / 2, my = h / 2;
    switch (code) {
    case 0x2500: l = r = 1; break;
    case 0x2502: u = d = 1; break;
    case 0x250c: r = d = 1; break;
    case 0x2510: l = d = 1; break;
    case 0x2514: r = u = 1; break;
    case 0x2518: l = u = 1; break;
    case 0x251c: r = u = d = 1; break;
    case 0x2524: l = u = d = 1; break;
    case 0x252c: l = r = d = 1; break;
    case 0x2534: l = r = u = 1; break;
    case 0x253c: l = r = u = d = 1; break;
    case 0x2580: return y < my ? 15 : 0;
    case 0x2584: return y >= my ? 15 : 0;
    case 0x2588: return 15;
    case 0x258c: return x < mx ? 15 : 0;
    case 0x2590: return x >= mx ? 15 : 0;
    case 0x2591: return 4;
    case 0x2592: return 8;
    case 0x2593: return 12;
    default: return 0;
    }
    if (y == my && ((l && x <= mx) || (r && x >= mx))) return 15;
    if (x == mx && ((u && y <= my) || (d && y >= my))) return 15;
    return 0;
}

static const int boxes[] = {
    0x2500, 0x2502, 0x250c, 0x2510, 0x2514, 0x2518, 0x251c, 0x2524, 0x252c, 0x2534, 0x253c,
    0x2580, 0x2584, 0x2588, 0x258c, 0x2590, 0x2591, 0x2592, 0x2593
};
#define NBOX ((int)(sizeof boxes / sizeof *boxes))

static void write_font(const char *dir)
{
    char path[512];
    FILE *f;
    int i, count = 0, height, ascent;
    double pen = face->scale < 1.2 ? 1.0 : floor(face->scale * 1.1 + 0.5), shift, half;

    /* ascent: rows above and including the baseline row */
    ascent = px(TOP) + 1;
    height = ascent + px(BOTTOM);
    if (face->bold) pen += face->scale < 1.4 ? 1 : floor(face->scale + 0.4);
    /* a pen of even width is centred between pixels */
    shift = fmod(pen, 2.0) == 0 ? 0.5 : 0;
    half = pen / 2;
    if (snprintf(path, sizeof path, "%s/%s", dir, face->file) >= (int)sizeof path) die("path too long", dir);
    f = fopen(path, "wb");
    if (!f) die("cannot write", path);
    for (i = 0; i < nglyphs; i++) count += glyphs[i].code >= 0;
    fwrite("N2DF", 1, 4, f);
    put(f, height, 1);
    put(f, ascent, 1);
    put(f, count + NBOX, 2);
    for (i = 0; i < nglyphs + NBOX; i++) {
        const struct glyph *g = i < nglyphs ? &glyphs[i] : NULL;
        int code = g ? g->code : boxes[i - nglyphs], w, x, y, left, nibble = -1;
        double scale_x = 1, gw = g ? width_of(g) : 5;
        struct tf t;

        if (code < 0) continue;
        t.sx = t.sy = 1;
        t.dx = t.dy = 0;
        t.exact = 0;
        if (face->mono) {
            w = 8;
            if (gw > 6) {
                scale_x = 6 / gw;
                gw = 6;
            }
            left = gw >= 5 ? 1 : gw >= 3 ? 2 : gw >= 1 ? 3 : 4;
        } else {
            left = face->gap;
            /* one side bearing on the left, one on the right: 2 pixels between stems */
            w = px(gw) + (int)pen + 2 * face->gap;
            if (g && (code == ' ' || code == 0xa0)) w = px(4);
        }
        t.sx = scale_x;
        nsegs = 0;
        if (g && g->base[0]) {
            const struct glyph *b = find(g->base), *a = find(g->accent);
            struct tf u = t;
            double top;
            if (!b || !a) die("cannot compose", g->name);
            outline(b, &t);
            top = g->base[0] >= 'A' && g->base[0] <= 'Z' ? 9 : 6;
            u.dx = width_of(b) * scale_x / 2;
            if (!strcmp(g->accent, "@cedilla")) top = 0;
            else if (top == 9) {                    /* little room above capitals */
                u.sy = 0.5;
                top = 10;
            }
            u.dy = top;
            outline(a, &u);
        } else if (g) {
            outline(g, &t);
        }
        put(f, code, 2);
        put(f, w, 1);
        for (y = 0; y < height; y++) {
            if (g) {        /* offsets and reaches as below, the reach with a margin */
                double fy = ascent - 1 - y, off = left + (face->italic ? fy * 0.21 - 0.6 : 0);
                if (face->bold && face->mono) spans(off, fy, 1.8);
                else spans(off + shift, fy + (face->bold ? shift : -shift), half + 0.6);
            }
            for (x = 0; x < w; x++) {
                int v = 0, k;
                if (!g) v = box(code, x, y, w, height);
                else {
                    double fy = ascent - 1 - y, fx = x - left, best = 1e9;
                    if (face->italic) fx -= fy * 0.21 - 0.6;
                    if (face->bold && face->mono) {     /* the pen would fill small letters: strike twice */
                        double d2;
                        for (k = 0; k < nsegs; k++) {
                            double d;
                            if (x < span[k].from || x >= span[k].to) continue;
                            d = distance(&segs[k], fx, fy);
                            d2 = distance(&segs[k], fx - 0.7, fy);
                            if (d < best) best = d;
                            if (d2 < best) best = d2;
                        }
                        best = 0.5 + 0.5 - best;
                    } else {
                        for (k = 0; k < nsegs; k++) {
                            double d;
                            if (x < span[k].from || x >= span[k].to) continue;
                            d = distance(&segs[k], fx - shift, fy + (face->bold ? shift : -shift));
                            if (d < best) best = d;
                        }
                        best = half + 0.5 - best;
                    }
                    if (best > 1) best = 1;
                    if (best > 0) v = (int)(pow(best, 0.75) * 15 + 0.5);
                }
                if (nibble < 0) nibble = v;
                else {
                    fputc(nibble | v << 4, f);
                    nibble = -1;
                }
            }
        }
        if (nibble >= 0) fputc(nibble, f);
    }
    if (ferror(f) || fclose(f)) die("cannot write", path);
}

int main(int argc, char **argv)
{
    size_t i;
    if (argc != 3) die("usage", "mkfont GLYPHS OUTDIR");
    read_glyphs(argv[1]);
    for (i = 0; i < sizeof faces / sizeof *faces; i++) {
        face = &faces[i];
        write_font(argv[2]);
    }
    return 0;
}
