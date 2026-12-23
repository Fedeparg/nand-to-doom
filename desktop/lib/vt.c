#include "vt.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "gfx.h"
#include "keymap.h"

enum { GROUND, ESC, ESC_INTER, CSI, OSC, OSC_ESC, STRING, STRING_ESC };

static const struct vt_cell blank;

/* ---- lines ---- */

static struct vt_line *lines_new(int rows, int cols)
{
    struct vt_line *l = calloc((size_t)rows, sizeof *l);
    int i;
    if (!l) return NULL;
    for (i = 0; i < rows; i++) {
        l[i].cell = calloc((size_t)cols, sizeof *l[i].cell);
        if (!l[i].cell) {
            while (i--) free(l[i].cell);
            free(l);
            return NULL;
        }
        l[i].n = cols;
    }
    return l;
}

static void lines_free(struct vt_line *l, int rows)
{
    int i;
    if (!l) return;
    for (i = 0; i < rows; i++) free(l[i].cell);
    free(l);
}

/* A blank cell in the current background */
static struct vt_cell erased(const struct vt *t)
{
    struct vt_cell c = blank;
    if (t->pen.attr & VT_BG) {
        c.attr = VT_BG;
        c.bg = t->pen.bg;
    }
    return c;
}

static void erase(struct vt *t, int row, int from, int to)
{
    struct vt_cell e = erased(t);
    int x;
    for (x = from; x < to; x++) t->line[row].cell[x] = e;
    if (to == t->cols) t->line[row].wrapped = 0;
    t->dirty[row] = 1;
}

static struct vt_line *hist_line(const struct vt *t, int back)      /* 1: the newest */
{
    return &t->hist[(t->hist_at - back + 2 * t->hist_max) % t->hist_max];
}

/* Copies the row to the history, without the blanks at its end. */
static void remember(struct vt *t, const struct vt_line *l)
{
    struct vt_line *h;
    int n = t->cols;

    t->top++;
    t->moved++;
    if (!t->hist_max) return;
    while (n > 0 && !l->cell[n - 1].ch && !l->cell[n - 1].attr) n--;
    h = &t->hist[t->hist_at];
    free(h->cell);
    h->cell = n ? malloc((size_t)n * sizeof *h->cell) : NULL;
    h->n = h->cell ? n : 0;
    h->wrapped = l->wrapped;
    if (h->n) memcpy(h->cell, l->cell, (size_t)n * sizeof *h->cell);
    t->hist_at = (t->hist_at + 1) % t->hist_max;
    if (t->kept < t->hist_max) t->kept++;
}

void vt_clear_history(struct vt *t)
{
    t->kept = 0;
    memset(t->dirty, 1, (size_t)t->rows);
}

static void scroll_up(struct vt *t, int top, int bottom, int n)
{
    int i;
    if (n > bottom - top + 1) n = bottom - top + 1;
    while (n-- > 0) {
        struct vt_line l = t->line[top];
        if (top == 0 && !t->alternate) remember(t, &l);
        for (i = top; i < bottom; i++) t->line[i] = t->line[i + 1];
        t->line[bottom] = l;
        erase(t, bottom, 0, t->cols);
    }
    memset(t->dirty + top, 1, (size_t)(bottom - top + 1));
}

static void scroll_down(struct vt *t, int top, int bottom, int n)
{
    int i;
    if (n > bottom - top + 1) n = bottom - top + 1;
    while (n-- > 0) {
        struct vt_line l = t->line[bottom];
        for (i = bottom; i > top; i--) t->line[i] = t->line[i - 1];
        t->line[top] = l;
        erase(t, top, 0, t->cols);
    }
    memset(t->dirty + top, 1, (size_t)(bottom - top + 1));
}

/* ---- cursor ---- */

static void go(struct vt *t, int x, int y)
{
    t->dirty[t->cy] = 1;
    t->cx = x < 0 ? 0 : x >= t->cols ? t->cols - 1 : x;
    t->cy = y < 0 ? 0 : y >= t->rows ? t->rows - 1 : y;
    t->dirty[t->cy] = 1;
}

static void line_feed(struct vt *t)
{
    t->dirty[t->cy] = 1;
    if (t->cy == t->region_bottom) scroll_up(t, t->region_top, t->region_bottom, 1);
    else if (t->cy < t->rows - 1) t->cy++;
    t->dirty[t->cy] = 1;
}

static void save(struct vt *t)
{
    t->saved.cx = t->cx;
    t->saved.cy = t->cy;
    t->saved.pen = t->pen;
    t->saved.graphics = t->graphics;
}

static void restore(struct vt *t)
{
    go(t, t->saved.cx, t->saved.cy);
    t->pen = t->saved.pen;
    t->graphics = t->saved.graphics;
}

static void reset(struct vt *t)
{
    int i;
    t->pen = blank;
    t->region_top = 0;
    t->region_bottom = t->rows - 1;
    t->insert = t->no_wrap = t->origin = t->graphics = t->graphics_g1 = t->shifted = 0;
    t->cursor_hidden = t->app_keys = t->paste_marks = 0;
    memset(&t->saved, 0, sizeof t->saved);
    for (i = 0; i < t->cols; i++) t->tabs[i] = i % 8 == 0;
}

static void alternate(struct vt *t, int on)
{
    struct vt_line *l;
    int i;
    if (on == t->alternate) return;
    l = t->line;
    t->line = t->other;
    t->other = l;
    t->alternate = on;
    if (on) {
        t->main_saved = t->saved;       /* vt_resize needs to know the row, however we came here */
        t->main_saved.cx = t->cx;
        t->main_saved.cy = t->cy;
        for (i = 0; i < t->rows; i++) erase(t, i, 0, t->cols);
    }
    memset(t->dirty, 1, (size_t)t->rows);
}

struct vt *vt_new(int cols, int rows, int history)
{
    struct vt *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->cols = cols;
    t->rows = rows;
    t->hist_max = history;
    t->line = lines_new(rows, cols);
    t->other = lines_new(rows, cols);
    t->hist = calloc((size_t)history + 1, sizeof *t->hist);
    t->dirty = malloc((size_t)rows);
    t->tabs = malloc((size_t)cols);
    if (!t->line || !t->other || !t->hist || !t->dirty || !t->tabs) {
        vt_free(t);
        return NULL;
    }
    memset(t->dirty, 1, (size_t)rows);
    reset(t);
    return t;
}

void vt_free(struct vt *t)
{
    lines_free(t->line, t->rows);
    lines_free(t->other, t->rows);
    lines_free(t->hist, t->hist_max);
    free(t->dirty);
    free(t->tabs);
    text_free(&t->reply);
    free(t);
}

/* Rows go to and come from the history so that the cursor stays on its line. */
void vt_resize(struct vt *t, int cols, int rows)
{
    struct vt_line *now, *other;
    unsigned char *tabs;
    char *dirty;
    int i, x, from = 0, first = 0, back = 0, main_y = t->alternate ? t->main_saved.cy : t->cy;
    struct vt_line *main_lines = t->alternate ? t->other : t->line;

    if (cols < 1) cols = 1;
    if (rows < 1) rows = 1;
    if (cols == t->cols && rows == t->rows) return;
    now = lines_new(rows, cols);
    other = lines_new(rows, cols);
    tabs = malloc((size_t)cols);
    dirty = malloc((size_t)rows);
    if (!now || !other || !tabs || !dirty) {
        lines_free(now, rows);
        lines_free(other, rows);
        free(tabs);
        free(dirty);
        return;
    }
    if (main_y >= rows) {                   /* the rows above leave the screen */
        first = main_y - rows + 1;
        for (i = 0; i < first; i++) remember(t, &main_lines[i]);
    } else if (rows > t->rows) {            /* history comes back */
        back = rows - t->rows < t->kept ? rows - t->rows : t->kept;
    }
    for (i = 0; i < rows; i++) {
        const struct vt_line *l;
        if (i < back) l = hist_line(t, back - i);
        else if (i - back + first < t->rows) l = &main_lines[i - back + first];
        else break;
        for (x = 0; x < cols && x < l->n; x++) now[i].cell[x] = l->cell[x];
        now[i].wrapped = l->wrapped && cols == t->cols;
    }
    if (back) {
        t->hist_at = (t->hist_at - back + t->hist_max) % t->hist_max;
        t->kept -= back;
        t->top -= back;
    }
    if (t->alternate) {                     /* its program will paint it again */
        from = t->cy >= rows ? t->cy - rows + 1 : 0;
        for (i = 0; i < rows && i + from < t->rows; i++)
            for (x = 0; x < cols && x < t->cols; x++) other[i].cell[x] = t->line[i + from].cell[x];
        t->main_saved.cy += back - first;
        t->cy -= from;
    } else {
        t->cy += back - first;
    }
    lines_free(t->line, t->rows);
    lines_free(t->other, t->rows);
    free(t->tabs);
    free(t->dirty);
    t->line = t->alternate ? other : now;
    t->other = t->alternate ? now : other;
    t->tabs = tabs;
    t->dirty = dirty;
    t->cols = cols;
    t->rows = rows;
    if (t->cx > cols) t->cx = cols;
    if (t->cy >= rows) t->cy = rows - 1;
    t->region_top = 0;
    t->region_bottom = rows - 1;
    for (i = 0; i < cols; i++) tabs[i] = i % 8 == 0;
    memset(dirty, 1, (size_t)rows);
}

const struct vt_line *vt_line(const struct vt *t, long n)
{
    if (n >= t->top && n < t->top + t->rows) return &t->line[n - t->top];
    if (n < t->top && n >= t->top - t->kept) return hist_line(t, (int)(t->top - n));
    return NULL;
}

void vt_text(const struct vt *t, long l0, int c0, long l1, int c1, struct text *out)
{
    long n;
    char b[4];
    for (n = l0; n <= l1; n++) {
        const struct vt_line *l = vt_line(t, n);
        int x = n == l0 ? c0 : 0, end = n == l1 ? c1 : t->cols, last;
        if (!l) continue;
        if (end > l->n) end = l->n;
        last = end;
        while (last > x && (!l->cell[last - 1].ch || l->cell[last - 1].ch == ' ') && !(l->wrapped && end == l->n)) last--;
        for (; x < last; x++) text_add(out, b, utf8_put(b, l->cell[x].ch ? l->cell[x].ch : ' '));
        if (n < l1 && !l->wrapped) text_add(out, "\n", 1);
    }
}

/* ---- characters ---- */

/* The VT100's line drawing characters, from '`' to '~' */
static const unsigned short drawing[31] = {
    0x25c6, 0x2592, 0x2409, 0x240c, 0x240d, 0x240a, 0xb0, 0xb1, 0x2424, 0x240b, 0x2518, 0x2510, 0x250c, 0x2514, 0x253c,
    0x23ba, 0x23bb, 0x2500, 0x23bc, 0x23bd, 0x251c, 0x2524, 0x2534, 0x252c, 0x2502, 0x2264, 0x2265, 0x3c0, 0x2260, 0xa3, 0xb7
};

static void put(struct vt *t, unsigned ch)
{
    struct vt_cell *c;

    if ((t->shifted ? t->graphics_g1 : t->graphics) && ch >= 0x60 && ch < 0x7f) ch = drawing[ch - 0x60];
    if (t->cx >= t->cols) {
        if (t->no_wrap) {
            t->cx = t->cols - 1;
        } else {
            t->line[t->cy].wrapped = 1;
            line_feed(t);
            t->cx = 0;
        }
    }
    c = t->line[t->cy].cell;
    if (t->insert) memmove(c + t->cx + 1, c + t->cx, (size_t)(t->cols - t->cx - 1) * sizeof *c);
    c += t->cx;
    *c = t->pen;
    c->ch = (unsigned short)(ch > 0xffff ? 0xfffd : ch);
    t->cx++;
    t->dirty[t->cy] = 1;
}

static void control(struct vt *t, int c)
{
    switch (c) {
    case 7: t->bell = 1; break;
    case 8: go(t, (t->cx >= t->cols ? t->cols : t->cx) - 1, t->cy); break;
    case 9: {
        int x = t->cx + 1;
        while (x < t->cols - 1 && !t->tabs[x]) x++;
        go(t, x, t->cy);
        break;
    }
    case 10: case 11: case 12: line_feed(t); break;
    case 13: go(t, 0, t->cy); break;
    case 14: t->shifted = 1; break;
    case 15: t->shifted = 0; break;
    default: break;
    }
}

/* ---- sequences ---- */

static int par(const struct vt *t, int i, int missing) { return i < t->nparam && t->param[i] > 0 ? t->param[i] : missing; }

static void set_mode(struct vt *t, int on)
{
    int i;
    for (i = 0; i < t->nparam; i++) {
        int p = t->param[i];
        if (!t->private_mark) {
            if (p == 4) t->insert = on;
            continue;
        }
        switch (p) {
        case 1: t->app_keys = on; break;
        case 6: t->origin = on; go(t, 0, on ? t->region_top : 0); break;
        case 7: t->no_wrap = !on; break;
        case 25: t->cursor_hidden = !on; t->dirty[t->cy] = 1; break;
        case 47: case 1047: alternate(t, on); break;
        case 1049:
            if (on && !t->alternate) {
                save(t);
                alternate(t, 1);
                go(t, 0, 0);
            } else if (!on && t->alternate) {
                alternate(t, 0);
                t->saved = t->main_saved;
                restore(t);
            }
            break;
        case 2004: t->paste_marks = on; break;
        default: break;
        }
    }
}

static void colours(struct vt *t)
{
    int i;
    struct vt_cell *p = &t->pen;
    if (!t->nparam) t->param[t->nparam++] = 0;
    for (i = 0; i < t->nparam; i++) {
        int v = t->param[i];
        if (v == 0) *p = blank;
        else if (v == 1) p->attr |= VT_BOLD;
        else if (v == 2) p->attr |= VT_DIM;
        else if (v == 4) p->attr |= VT_UNDERLINE;
        else if (v == 7) p->attr |= VT_REVERSE;
        else if (v == 22) p->attr &= (unsigned short)~(VT_BOLD | VT_DIM);
        else if (v == 24) p->attr &= (unsigned short)~VT_UNDERLINE;
        else if (v == 27) p->attr &= (unsigned short)~VT_REVERSE;
        else if ((v >= 30 && v < 38) || (v >= 90 && v < 98)) p->fg = (unsigned char)(v < 90 ? v - 30 : v - 82), p->attr |= VT_FG;
        else if ((v >= 40 && v < 48) || (v >= 100 && v < 108)) p->bg = (unsigned char)(v < 100 ? v - 40 : v - 92), p->attr |= VT_BG;
        else if (v == 39) p->attr &= (unsigned short)~VT_FG;
        else if (v == 49) p->attr &= (unsigned short)~VT_BG;
        else if (v == 38 || v == 48) {
            int c = -1;
            if (i + 2 < t->nparam && t->param[i + 1] == 5) {
                c = t->param[i + 2] & 255;
                i += 2;
            } else if (i + 4 < t->nparam && t->param[i + 1] == 2) {     /* the nearest of the cube */
                c = 16 + (t->param[i + 2] & 255) * 6 / 256 * 36 + (t->param[i + 3] & 255) * 6 / 256 * 6 +
                    (t->param[i + 4] & 255) * 6 / 256;
                i += 4;
            }
            if (c < 0) return;
            if (v == 38) p->fg = (unsigned char)c, p->attr |= VT_FG;
            else p->bg = (unsigned char)c, p->attr |= VT_BG;
        }
    }
}

static void csi(struct vt *t, int c)
{
    int n = par(t, 0, 1), i, x = t->cx >= t->cols ? t->cols - 1 : t->cx, y = t->cy;
    struct vt_cell *cell = t->line[y].cell;

    if (t->inter) return;
    if (t->private_mark && c != 'h' && c != 'l' && c != 'J' && c != 'K') return;
    if (n > 9999) n = 9999;
    switch (c) {
    case 'A': go(t, x, y >= t->region_top && y - n < t->region_top ? t->region_top : y - n); break;
    case 'B': case 'e': go(t, x, y <= t->region_bottom && y + n > t->region_bottom ? t->region_bottom : y + n); break;
    case 'C': case 'a': go(t, x + n, y); break;
    case 'D': go(t, x - n, y); break;
    case 'E': go(t, 0, y + n); break;
    case 'F': go(t, 0, y - n); break;
    case 'G': case '`': go(t, n - 1, y); break;
    case 'd': go(t, x, n - 1); break;
    case 'H': case 'f': go(t, par(t, 1, 1) - 1, n - 1 + (t->origin ? t->region_top : 0)); break;
    case 'J':
        n = par(t, 0, 0);
        if (n == 0) {
            erase(t, y, x, t->cols);
            for (i = y + 1; i < t->rows; i++) erase(t, i, 0, t->cols);
        } else if (n == 1) {
            for (i = 0; i < y; i++) erase(t, i, 0, t->cols);
            erase(t, y, 0, x + 1);
        } else if (n == 2) {
            for (i = 0; i < t->rows; i++) erase(t, i, 0, t->cols);
        } else if (n == 3) {
            vt_clear_history(t);
        }
        break;
    case 'K':
        n = par(t, 0, 0);
        erase(t, y, n == 0 ? x : 0, n == 1 ? x + 1 : t->cols);
        break;
    case 'L': if (y >= t->region_top && y <= t->region_bottom) scroll_down(t, y, t->region_bottom, n); break;
    case 'M':
        if (y >= t->region_top && y <= t->region_bottom) {
            int hist = t->alternate;        /* deleted lines are not history */
            t->alternate = 1;
            scroll_up(t, y, t->region_bottom, n);
            t->alternate = hist;
        }
        break;
    case 'P':
        if (n > t->cols - x) n = t->cols - x;
        memmove(cell + x, cell + x + n, (size_t)(t->cols - x - n) * sizeof *cell);
        erase(t, y, t->cols - n, t->cols);
        break;
    case '@':
        if (n > t->cols - x) n = t->cols - x;
        memmove(cell + x + n, cell + x, (size_t)(t->cols - x - n) * sizeof *cell);
        erase(t, y, x, x + n);
        break;
    case 'X': erase(t, y, x, x + n > t->cols ? t->cols : x + n); break;
    case 'S': scroll_up(t, t->region_top, t->region_bottom, n); break;
    case 'T': scroll_down(t, t->region_top, t->region_bottom, n); break;
    case 'm': colours(t); break;
    case 'r': {
        int bottom = par(t, 1, t->rows);
        if (bottom > t->rows) bottom = t->rows;
        if (n >= bottom) break;
        t->region_top = n - 1;
        t->region_bottom = bottom - 1;
        go(t, 0, t->origin ? t->region_top : 0);
        break;
    }
    case 's': save(t); break;
    case 'u': restore(t); break;
    case 'g':
        n = par(t, 0, 0);
        if (n == 0) t->tabs[x] = 0;
        else if (n == 3) memset(t->tabs, 0, (size_t)t->cols);
        break;
    case 'h': set_mode(t, 1); break;
    case 'l': set_mode(t, 0); break;
    case 'n':
        if (n == 5) text_add(&t->reply, "\033[0n", 4);
        if (n == 6) text_printf(&t->reply, "\033[%d;%dR", y + 1 - (t->origin ? t->region_top : 0), x + 1);
        break;
    case 'c': if (par(t, 0, 0) == 0) text_add(&t->reply, "\033[?1;2c", 7); break;
    default: break;
    }
}

static void escape(struct vt *t, int c)
{
    int i;
    t->state = GROUND;
    switch (c) {
    case '[':
        t->state = CSI;
        t->nparam = t->private_mark = t->inter = 0;
        break;
    case ']':
        t->state = OSC;
        t->nosc = 0;
        break;
    case 'P': case '_': case '^': case 'X': t->state = STRING; break;
    case '(': case ')': case '*': case '+': case '#': case '%': case ' ':
        t->state = ESC_INTER;
        t->inter = c;
        break;
    case '7': save(t); break;
    case '8': restore(t); break;
    case 'D': line_feed(t); break;
    case 'E': line_feed(t); go(t, 0, t->cy); break;
    case 'M':
        if (t->cy == t->region_top) scroll_down(t, t->region_top, t->region_bottom, 1);
        else go(t, t->cx, t->cy - 1);
        break;
    case 'H': if (t->cx < t->cols) t->tabs[t->cx] = 1; break;
    case 'c':
        alternate(t, 0);
        reset(t);
        for (i = 0; i < t->rows; i++) erase(t, i, 0, t->cols);
        go(t, 0, 0);
        break;
    default: break;
    }
}

static void osc_end(struct vt *t)
{
    t->osc[t->nosc] = 0;
    t->state = GROUND;
    if ((t->osc[0] == '0' || t->osc[0] == '2') && t->osc[1] == ';') {
        strncpy(t->title, t->osc + 2, sizeof t->title - 1);
        t->title_changed = 1;
    }
}

static void parameter(struct vt *t, int c)
{
    if (!t->nparam) {
        t->nparam = 1;
        t->param[0] = 0;
    }
    if (c == ';' || c == ':') {
        if (t->nparam < 16) t->param[t->nparam++] = 0;
    } else if (t->param[t->nparam - 1] < 100000) {
        t->param[t->nparam - 1] = t->param[t->nparam - 1] * 10 + c - '0';
    }
}

static void printable(struct vt *t, unsigned char c)        /* a byte of UTF-8 */
{
    if (t->nutf && (c & 0xc0) != 0x80) {                    /* cut short */
        t->nutf = 0;
        put(t, 0xfffd);
    }
    if (c < 0x80) {
        put(t, c);
        return;
    }
    if (!t->nutf) {
        t->needed = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
        if (c < 0xc0 || c > 0xf4) {
            put(t, 0xfffd);
            return;
        }
    }
    t->utf[t->nutf++] = c;
    if (t->nutf == t->needed) {
        int used;
        t->nutf = 0;
        put(t, utf8_next((char *)t->utf, t->needed, &used));
    }
}

void vt_write(struct vt *t, const char *s, int len)
{
    int i;
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (t->state == OSC || t->state == STRING || t->state == OSC_ESC || t->state == STRING_ESC) {
            int osc = t->state == OSC || t->state == OSC_ESC, esc = t->state == OSC_ESC || t->state == STRING_ESC;
            if (c == 7 || (esc && c == '\\')) {
                if (osc) osc_end(t);
                else t->state = GROUND;
            } else if (c == 27) {
                t->state = osc ? OSC_ESC : STRING_ESC;
            } else if (c == 24 || c == 26) {
                t->state = GROUND;
            } else {
                t->state = osc ? OSC : STRING;
                if (osc && t->nosc < (int)sizeof t->osc - 1) t->osc[t->nosc++] = (char)c;
            }
            continue;
        }
        if (c < 32) {                       /* controls work even inside sequences */
            if (c == 27) t->state = ESC;
            else if (c == 24 || c == 26) t->state = GROUND;
            else control(t, c);
            continue;
        }
        if (c == 127) continue;
        switch (t->state) {
        case GROUND: printable(t, c); break;
        case ESC: escape(t, c); break;
        case ESC_INTER:
            if (t->inter == '(') t->graphics = c == '0';
            else if (t->inter == ')') t->graphics_g1 = c == '0';
            t->state = GROUND;
            break;
        default:                            /* CSI */
            if ((c >= '0' && c <= '9') || c == ';' || c == ':') parameter(t, c);
            else if (c >= '<' && c <= '?') t->private_mark = c;
            else if (c < '0') t->inter = c;
            else {
                t->state = GROUND;
                if (c >= '@') csi(t, c);
            }
            break;
        }
    }
}

/* ---- keys ---- */

int vt_key(const struct vt *t, int usage, unsigned ch, int mods, char out[16])
{
    static const struct { short usage; char final; short number; } keys[] = {
        { K_UP, 'A', 0 }, { K_DOWN, 'B', 0 }, { K_RIGHT, 'C', 0 }, { K_LEFT, 'D', 0 }, { K_HOME, 'H', 0 }, { K_END, 'F', 0 },
        { K_F1, 'P', 0 }, { K_F1 + 1, 'Q', 0 }, { K_F1 + 2, 'R', 0 }, { K_F1 + 3, 'S', 0 },
        { K_INSERT, '~', 2 }, { K_DELETE, '~', 3 }, { K_PGUP, '~', 5 }, { K_PGDN, '~', 6 }, { K_F1 + 4, '~', 15 },
        { K_F1 + 5, '~', 17 }, { K_F1 + 6, '~', 18 }, { K_F1 + 7, '~', 19 }, { K_F1 + 8, '~', 20 }, { K_F1 + 9, '~', 21 },
        { K_F1 + 10, '~', 23 }, { K_F1 + 11, '~', 24 }
    };
    unsigned i;
    int n = 0, m = 1 + (mods & MOD_SHIFT ? 1 : 0) + (mods & MOD_ALT ? 2 : 0) + (mods & MOD_CTRL ? 4 : 0);

    for (i = 0; i < sizeof keys / sizeof *keys; i++) {
        if (keys[i].usage != usage) continue;
        if (keys[i].number) return m > 1 ? sprintf(out, "\033[%d;%d~", keys[i].number, m) : sprintf(out, "\033[%d~", keys[i].number);
        if (m > 1) return sprintf(out, "\033[1;%d%c", m, keys[i].final);
        return sprintf(out, "\033%c%c", t->app_keys || (keys[i].final >= 'P') ? 'O' : '[', keys[i].final);
    }
    if (!ch) return 0;
    if (ch == '\t' && (mods & MOD_SHIFT)) return sprintf(out, "\033[Z");
    if (mods & MOD_ALT) out[n++] = 27;
    if (ch == '\n') out[n++] = '\r';
    else if (ch == 8) out[n++] = mods & MOD_CTRL ? 8 : 127;
    else if (mods & MOD_CTRL) {
        if (ch >= 'a' && ch <= 'z') out[n++] = (char)(ch - 'a' + 1);
        else if (ch == ' ' || ch == '2' || ch == '@') out[n++] = 0;
        else if (ch >= '[' && ch <= '_') out[n++] = (char)(ch - '@');
        else if (ch == '-' || ch == '/') out[n++] = 31;
        else return 0;
    } else n += utf8_put(out + n, ch);
    return n;
}
