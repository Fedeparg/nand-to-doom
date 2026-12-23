#include "layout.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_COLS 64
#define FAR (1 << 28)                   /* no place is further away, and no line longer; a few of these still fit an int */
#define COL_MAX (1 << 20)               /* no column is wider */
#define ITEMS_MAX 200000                /* text after so many is left out */

struct flow { int y, margin, minus; };  /* margins waiting for something to come after them, collapsed */

/* A line being filled. Its pieces are ranges of items that stay together. */
struct piece { int item, count, x, w, up, down, valign; };
struct line {
    struct flow *flow;
    const struct style *block;          /* of the block it is in */
    int x0, width, x;
    struct piece piece[256];
    int n;
    int space;                          /* width of the space before the next word, 0 if none */
    int may_break;                      /* and whether the line may end there */
    int bp, blen, bw, bx;               /* the last place where it may end: before piece bp, or inside it after blen bytes
                                           (then bw wide); bx: where the rest begins. bp < 0: nowhere */
};

/* List item whose bullet or number is not drawn yet; NULL if there is none */
struct marker { struct node *item; int x, number; };

struct ctx {
    struct layout *l;
    struct node *link;
    struct marker marker;
    int number;                         /* of the list item that comes next */
};

static int sum(int a, int b)            /* of two places or sizes */
{
    int s = a + b;
    return s < -FAR ? -FAR : s > FAR ? FAR : s;
}

/* ---- fonts ---- */

static const struct font *font_of(const struct style *st)
{
    int which;
    if (st->mono) which = st->bold ? F_MONO_BOLD : F_MONO;
    else if (st->size <= 14) which = st->bold ? F_SMALL_BOLD : F_SMALL;
    else if (st->size < 19) which = st->bold ? (st->italic ? F_BOLD_ITALIC : F_BOLD) : st->italic ? F_ITALIC : F_TEXT;
    else if (st->size < 22) which = st->bold ? F_H3 : F_20;
    else if (st->size < 28) which = st->bold ? F_H2 : F_24;
    else which = st->bold ? F_H1 : F_32;
    return font_get(which);
}

static int line_height(const struct style *st, const struct font *f)
{
    int h = st->line_height < 0 ? -st->line_height : st->line_height ? st->size * st->line_height / 100 : f->height;
    return h;
}

/* ---- items ---- */

static struct item *new_item(struct ctx *c, int kind)
{
    struct layout *l = c->l;
    struct item *i;
    if (l->n == l->cap) {
        l->cap = l->cap * 2 + 256;
        l->item = realloc(l->item, (size_t)l->cap * sizeof *l->item);
        if (!l->item) {
            fprintf(stderr, "out of memory for the page\n");
            exit(1);
        }
    }
    i = &l->item[l->n++];
    memset(i, 0, sizeof *i);
    i->kind = (unsigned char)kind;
    i->link = c->link;
    return i;
}

static void shift(struct layout *l, int from, int to, int dx, int dy)
{
    for (; from < to; from++) {
        l->item[from].x = sum(l->item[from].x, dx);
        l->item[from].y = sum(l->item[from].y, dy);
    }
}

static void note_place(struct ctx *c, const struct node *n, int y)
{
    struct layout *l = c->l;
    if (!n->attrs || (!node_attr(n, "id") && !(n->tag == TAG_a && node_attr(n, "name")))) return;
    if (l->nplaces == l->places_cap) {
        l->places_cap = l->places_cap * 2 + 32;
        l->place = realloc(l->place, (size_t)l->places_cap * sizeof *l->place);
        if (!l->place) exit(1);
    }
    l->place[l->nplaces].node = n;
    l->place[l->nplaces++].y = y;
}

/* ---- vertical flow ---- */

static void add_margin(struct flow *f, int m)
{
    if (m > f->margin) f->margin = m;
    if (m < f->minus) f->minus = m;
}

static void settle(struct flow *f)
{
    f->y = sum(f->y, f->margin + f->minus);
    f->margin = f->minus = 0;
}

/* ---- list markers ---- */

static void roman(int n, char *out)
{
    static const struct { int v; const char *s; } r[] = { { 1000, "m" }, { 900, "cm" }, { 500, "d" }, { 400, "cd" }, { 100, "c" }, { 90, "xc" },
        { 50, "l" }, { 40, "xl" }, { 10, "x" }, { 9, "ix" }, { 5, "v" }, { 4, "iv" }, { 1, "i" } };
    unsigned i;
    *out = 0;
    if (n > 0 && n < 4000)
        for (i = 0; i < sizeof r / sizeof *r; i++)
            for (; n >= r[i].v; n -= r[i].v) strcat(out, r[i].s);
}

static void put_marker(struct ctx *c, int baseline)
{
    struct node *n = c->marker.item;
    const struct style *st = n->style;
    const struct font *f = font_of(st);
    char text[32];
    int number = c->marker.number, i;
    struct item *it;
    struct node *link = c->link;

    c->marker.item = NULL;
    if (st->list == LIST_NONE) return;
    switch (st->list) {
    case LIST_DISC: strcpy(text, "\342\200\242"); break;
    case LIST_CIRCLE: strcpy(text, "\302\260"); break;
    case LIST_SQUARE: strcpy(text, "\302\267"); break;
    case LIST_ALPHA: case LIST_UPPER_ALPHA: sprintf(text, "%c.", (number > 0 ? (number - 1) % 26 : 0) + (st->list == LIST_ALPHA ? 'a' : 'A')); break;
    case LIST_ROMAN: case LIST_UPPER_ROMAN:
        roman(number, text);
        if (st->list == LIST_UPPER_ROMAN) for (i = 0; text[i]; i++) text[i] = (char)toupper((unsigned char)text[i]);
        strcat(text, ".");
        break;
    default: sprintf(text, "%d.", number); break;
    }
    c->link = NULL;
    it = new_item(c, I_TEXT);
    c->link = link;
    it->font = f;
    it->c = st->fg;
    it->text = arena_text(&c->l->mem, text, (int)strlen(text));
    it->len = (int)strlen(text);
    it->w = font_width(f, text, -1);
    it->h = f->height;
    it->x = c->marker.x - 8 - it->w;
    it->y = baseline - f->ascent;
    it->node = n;
}

/* ---- lines ---- */

static void line_reset(struct line *ln)
{
    ln->n = ln->x = ln->space = 0;
    ln->bp = -1;
}

/* Puts the line on the page. forced: also an empty one (<br>). */
static void line_end(struct ctx *c, struct line *ln, int forced)
{
    const struct font *f = font_of(ln->block);
    int i, h = line_height(ln->block, f), up = f->ascent + (h - f->height) / 2, down = h - up, dx = 0;

    if (!ln->n && !forced) {
        line_reset(ln);
        return;
    }
    settle(ln->flow);
    for (i = 0; i < ln->n; i++) {
        struct piece *p = &ln->piece[i];
        if (p->valign == V_TOP || p->valign == V_MIDDLE || p->valign == V_BOTTOM) {     /* not by the baseline */
            int all = p->up + p->down;
            p->up = p->valign == V_TOP ? up : p->valign == V_MIDDLE ? all / 2 + 5 : all - down;
            p->down = all - p->up;
        }
        if (p->up > up) up = p->up;
        if (p->down > down) down = p->down;
    }
    if (ln->block->align && ln->x < ln->width) dx = (ln->width - ln->x) / (ln->block->align == ALIGN_CENTER ? 2 : 1);
    for (i = 0; i < ln->n; i++) {
        struct piece *p = &ln->piece[i];
        shift(c->l, p->item, p->item + p->count, ln->x0 + p->x + dx, ln->flow->y + up - p->up);
    }
    if (c->marker.item) put_marker(c, ln->flow->y + up);
    if (ln->x0 + ln->x + dx > c->l->w) c->l->w = ln->x0 + ln->x + dx;
    ln->flow->y = sum(ln->flow->y, up + down);
    line_reset(ln);
}

/* Ends the line at the last possible place and goes on with the rest. */
static void line_break(struct ctx *c, struct line *ln)
{
    static struct piece rest[256];
    int n = 0, i, from = ln->bp, bx = ln->bx;

    if (ln->blen) {                     /* inside a text: cut it in two */
        struct piece *p = &ln->piece[from];
        struct item *new, *old;
        new = new_item(c, I_TEXT);
        old = &c->l->item[p->item];
        *new = *old;
        new->text += ln->blen + 1;      /* without the space */
        new->len -= ln->blen + 1;
        old->len = ln->blen;
        new->w = p->x + p->w - bx;
        old->w = ln->bw;
        rest[n] = *p;
        rest[n].item = c->l->n - 1;
        rest[n].x = bx;
        rest[n++].w = new->w;
        p->w = ln->bw;
        from++;
    }
    for (i = from; i < ln->n && n < 256; i++) rest[n++] = ln->piece[i];
    i = ln->x;
    ln->n = from;
    ln->x = from ? ln->piece[from - 1].x + ln->piece[from - 1].w : 0;
    line_end(c, ln, 0);
    ln->x = i - bx;
    for (i = 0; i < n; i++) {
        ln->piece[i] = rest[i];
        ln->piece[i].x -= bx;
    }
    ln->n = n;
}

static void break_here(struct line *ln)         /* the line may end before what comes next */
{
    ln->bp = ln->n;
    ln->blen = 0;
    ln->bx = ln->x;
}

static struct piece *add_piece(struct ctx *c, struct line *ln, int item, int count, int w, int up, int down, int valign)
{
    struct piece *p;
    if (ln->n == 256) line_end(c, ln, 0);
    p = &ln->piece[ln->n++];
    p->item = item;
    p->count = count;
    p->x = ln->x;
    p->w = w;
    p->up = up;
    p->down = down;
    p->valign = valign;
    ln->x = sum(ln->x, w);
    return p;
}

/* The space that was waiting: before the next thing, unless the line has only begun */
static void take_space(struct line *ln)
{
    if (!ln->space) return;
    if (ln->n) {
        ln->x = sum(ln->x, ln->space);
        if (ln->may_break) break_here(ln);
    }
    ln->space = 0;
}

/* Something that is not text: items from..end of the list, laid out at (0, 0) */
static void add_atom(struct ctx *c, struct line *ln, int from, int w, int h, int below, const struct style *st)
{
    if (st->space != WS_NOWRAP && st->space != WS_PRE && ln->n && !ln->space) break_here(ln);
    take_space(ln);
    add_piece(c, ln, from, c->l->n - from, w, h - below, below, st->valign);
    if (ln->x > ln->width && ln->bp > 0) line_break(c, ln);
}

static void add_text(struct ctx *c, struct line *ln, struct node *n, const struct style *st, const char *s, int len)
{
    const struct font *f = font_of(st);
    int w = font_width(f, s, len), h = line_height(st, f), up = f->ascent + (h - f->height) / 2, space = ln->space;
    struct piece *p = ln->n ? &ln->piece[ln->n - 1] : NULL;
    struct item *it = p && p->count == 1 ? &c->l->item[p->item] : NULL;
    int wraps = st->space == WS_NORMAL || st->space == WS_PRE_WRAP;

    if (it && it->kind == I_TEXT && it->node == n && it->text + it->len + (space ? 1 : 0) == s && p->item == c->l->n - 1) {
        if (space && ln->may_break) {           /* goes on in the same item */
            ln->bp = ln->n - 1;
            ln->blen = it->len;
            ln->bw = p->w;
            ln->bx = ln->x + space;
        }
        ln->space = 0;
        it->len += (space ? 1 : 0) + len;
        p->w += space + w;
        it->w = p->w;
        ln->x = sum(ln->x, space + w);
    } else {
        take_space(ln);
        it = new_item(c, I_TEXT);
        it->font = f;
        it->c = st->fg;
        it->underline = st->underline;
        it->strike = st->strike;
        it->node = n;
        it->text = s;
        it->len = len;
        it->w = w;
        it->h = f->height;
        if (st->valign == V_SUPER) up += 5;
        if (st->valign == V_SUB) up -= 3;
        it->y = (h - f->height) / 2;            /* within the line */
        add_piece(c, ln, c->l->n - 1, 1, w, up, h - up, V_BASELINE);
    }
    if (ln->x <= ln->width || !wraps) return;
    if (ln->bp > 0 || (ln->bp == 0 && ln->blen)) line_break(c, ln);
    while (ln->x > ln->width && ln->n && c->l->n < ITEMS_MAX) {         /* a word longer than the line */
        int fit, rest;
        p = &ln->piece[ln->n - 1];
        it = &c->l->item[p->item];
        if (it->kind != I_TEXT || p->count != 1) return;
        fit = font_fit(it->font, it->text, it->len, ln->width - p->x);
        if (fit <= 0) {
            int used;
            if (p->x > 0) return;               /* it began behind something else that cannot be parted from it */
            utf8_next(it->text, it->len, &used);
            fit = used;
        }
        if (fit >= it->len) return;
        s = it->text + fit;
        len = it->len - fit;
        it->len = fit;
        w = font_width(it->font, it->text, fit);
        rest = p->w - w;                        /* not measured again: a long word would take for ever */
        ln->x -= rest;
        it->w = p->w = w;
        line_end(c, ln, 0);
        {
            struct item *new = new_item(c, I_TEXT);
            it = &c->l->item[p->item];
            *new = *it;
            new->x = 0;
            new->y = (h - f->height) / 2;
            new->text = s;
            new->len = len;
            new->w = rest;
            add_piece(c, ln, c->l->n - 1, 1, new->w, up, h - up, V_BASELINE);
        }
    }
}

static void text_node(struct ctx *c, struct line *ln, struct node *n, const struct style *st)
{
    const struct font *f = font_of(st);
    char *t, *q;
    const char *s = n->text, *end = n->text + n->len;

    if (st->space == WS_PRE || st->space == WS_PRE_WRAP) {
        int col = 0, tabs = 0;
        for (; s < end; s++) tabs += *s == '\t';
        s = n->text;
        q = t = arena_get(&c->l->mem, (size_t)n->len + 7 * (size_t)tabs + 1);
        while (s < end) {                       /* tabs to spaces, then line by line */
            if (*s == '\t') do *q++ = ' '; while (++col % 8);
            else if (*s == '\n') *q++ = '\n', col = 0;
            else if ((*s & 0xc0) == 0x80) *q++ = *s;
            else if (*s != '\r') *q++ = *s, col++;
            s++;
        }
        *q = 0;
        for (;;) {
            int len = (int)strcspn(t, "\n");
            if (len) add_text(c, ln, n, st, t, len);
            if (!t[len] || c->l->n >= ITEMS_MAX) return;
            line_end(c, ln, 1);
            t += len + 1;
        }
    }
    q = t = arena_get(&c->l->mem, (size_t)n->len + 1);      /* one space between words */
    for (; s < end; s++) {
        if (isspace((unsigned char)*s)) {
            if (q == t || q[-1] != ' ') *q++ = ' ';
        } else if ((unsigned char)*s == 0xc2 && s + 1 < end && (unsigned char)s[1] == 0xad) {
            s++;                                /* a soft hyphen */
        } else {
            *q++ = *s;
        }
    }
    *q = 0;
    while (*t && c->l->n < ITEMS_MAX) {
        int len;
        if (*t == ' ') {
            t++;
            if (!ln->space) {
                ln->space = font_width(f, " ", 1);
                ln->may_break = st->space != WS_NOWRAP;
            }
            continue;
        }
        len = (int)strcspn(t, " ");
        add_text(c, ln, n, st, t, len);
        t += len;
    }
}

/* ---- pictures and form fields ---- */

static int picture_size(const struct node *n, int avail, int *w, int *h)        /* 0 if there is only its text */
{
    const struct picture *p = n->extra;
    const struct style *st = n->style;
    int have = p && p->state == PIC_READY, iw = have ? p->im.w : 0, ih = have ? p->im.h : 0;
    int dw = st->width.is_auto ? -1 : length_px(st->width, avail), dh = st->height.is_auto || st->height.percent ? -1 : st->height.v;

    if (dw < 0 && dh < 0) {
        if (!have) return 0;
        dw = iw;
        dh = ih;
    } else if (dw < 0) {
        dw = have ? (int)((long long)iw * dh / ih) : dh;
    } else if (dh < 0) {
        dh = have ? (int)((long long)ih * dw / iw) : dw;
    }
    if (!st->max_width.is_auto) {
        int m = length_px(st->max_width, avail);
        if (dw > m && dw > 0) dh = (int)((long long)dh * m / dw), dw = m;
    }
    *w = dw > 4000 ? 4000 : dw;
    *h = dh > 8000 ? 8000 : dh;
    return 1;
}

static const char *label_of(const struct node *n, const struct control *k)
{
    const char *v = node_attr(n, "value"), *type = node_attr(n, "type");
    if (n->tag == TAG_button) return k->value.s ? k->value.s : "";
    return v ? v : type && !strcmp(type, "reset") ? "Reset" : type && !strcmp(type, "button") ? "" : "Submit";
}

static void control_size(const struct node *n, int *w, int *h)
{
    const struct control *k = n->extra;
    const char *v;
    int size;
    *h = 26;
    switch (k->kind) {
    case CTL_CHECK: case CTL_RADIO: *w = *h = 14; break;
    case CTL_BUTTON: *w = font_width(font_get(F_TEXT), label_of(n, k), -1) + 24; break;
    default:
        v = node_attr(n, n->tag == TAG_textarea ? "cols" : "size");
        size = v ? atoi(v) : 24;
        *w = (size < 1 ? 24 : size > 100 ? 100 : size) * 8 + 12;
        if (n->tag == TAG_textarea) {
            v = node_attr(n, "rows");
            size = v ? atoi(v) : 3;
            *h = (size < 1 ? 1 : size > 40 ? 40 : size) * 18 + 8;
        }
        break;
    }
    if (n->style && !n->style->width.is_auto && !n->style->width.percent && n->style->width.v > 10) *w = n->style->width.v;
}

/* ---- blocks ---- */

static int is_block(const struct node *n)
{
    int d = n->style->display;
    return d == D_BLOCK || d == D_LIST_ITEM || d >= D_TABLE;
}

static void inside(struct ctx *c, struct line *ln, struct node *n);
static void block_box(struct ctx *c, struct node *n, struct flow *f, int x, int avail);
static void measure(struct node *n, int *min, int *max);

/* The contents of a block, from f->y on */
static void contents(struct ctx *c, struct node *n, struct flow *f, int x, int w)
{
    struct line *ln = malloc(sizeof *ln);
    if (!ln) exit(1);
    ln->flow = f;
    ln->block = n->style;
    ln->x0 = x;
    ln->width = w > 1 ? w : 1;
    line_reset(ln);
    inside(c, ln, n);
    line_end(c, ln, 0);
    free(ln);
}

static int edge(const struct style *st, int k, int avail) { return st->border[k] + length_px(st->padding[k], avail); }

static void boundary(struct ctx *c, int item, const struct style *st, int x, int y, int w, int h)
{
    struct item *it;
    int k;
    if (item >= 0) {
        it = &c->l->item[item];
        it->x = x;
        it->y = y;
        it->w = w;
        it->h = h;
        it->c = st->bg;
    }
    for (k = 0; k < 4; k++) {
        if (!st->border[k]) continue;
        it = new_item(c, I_RECT);
        it->c = st->border_color[k];
        it->x = k == 1 ? x + w - st->border[1] : x;
        it->y = k == 2 ? y + h - st->border[2] : y;
        it->w = k & 1 ? st->border[k] : w;
        it->h = k & 1 ? h : st->border[k];
    }
}

static void inline_block(struct ctx *c, struct line *ln, struct node *n)
{
    const struct style *st = n->style;
    int from = c->l->n, min, max, side = edge(st, 1, ln->width) + edge(st, 3, ln->width), w, bg = -1, ml = length_px(st->margin[3], ln->width);
    struct flow f = { 0, 0, 0 };
    struct marker marker = c->marker;

    measure(n, &min, &max);
    w = !st->width.is_auto ? length_px(st->width, ln->width) : max < ln->width - side ? max : min > ln->width - side ? min : ln->width - side;
    c->marker.item = NULL;
    if (st->has_bg) bg = c->l->n, new_item(c, I_RECT);
    f.y = edge(st, 0, ln->width);
    contents(c, n, &f, ml + edge(st, 3, ln->width), w);
    settle(&f);
    f.y = sum(f.y, edge(st, 2, ln->width));
    if (!st->height.is_auto && !st->height.percent && f.y < st->height.v) f.y = st->height.v;
    boundary(c, bg, st, ml, 0, w + side, f.y);
    c->marker = marker;
    add_atom(c, ln, from, w + side + ml + length_px(st->margin[1], ln->width), f.y, 5 + edge(st, 2, ln->width), st);
}

static int list_number(const struct node *n, const char *name, int missing)
{
    const char *v = node_attr(n, name);
    int k = v ? atoi(v) : missing;
    return k < -100000000 ? -100000000 : k > 100000000 ? 100000000 : k;
}

static void inside(struct ctx *c, struct line *ln, struct node *n)
{
    struct node *k;
    int number = list_number(n, "start", 1);
    for (k = n->first; k; k = k->next) {
        const struct style *st = k->style;
        struct node *link = c->link;
        int w, h, from = c->l->n;
        struct item *it;

        if (k->tag == TAG_NONE) {
            if (!n->style->hidden) text_node(c, ln, k, n->style);
            continue;
        }
        c->number = list_number(k, "value", number);
        if (k->tag == TAG_li) number = c->number + 1;
        if (st->display == D_NONE) continue;
        note_place(c, k, ln->flow->y + ln->flow->margin);
        if (k->tag == TAG_br) {
            line_end(c, ln, 1);
            continue;
        }
        if (k->tag == TAG_a && node_attr(k, "href")) c->link = k;
        if (k->tag == TAG_img) {
            const char *alt = node_attr(k, "alt");
            if (picture_size(k, ln->width, &w, &h)) {
                int ml = length_px(st->margin[3], ln->width), mr = length_px(st->margin[1], ln->width);
                it = new_item(c, I_IMAGE);
                it->node = k;
                it->x = ml;
                it->w = w;
                it->h = h;
                if (st->display == D_BLOCK) {
                    line_end(c, ln, 0);
                    add_atom(c, ln, from, w + ml + mr, h, 0, st);
                    line_end(c, ln, 0);
                } else {
                    add_atom(c, ln, from, w + ml + mr, h, 0, st);
                }
            } else if (alt && *alt) {
                struct node *t = arena_get(&c->l->mem, sizeof *t);
                t->text = alt;
                t->len = (int)strlen(alt);
                text_node(c, ln, t, st);
            }
        } else if (k->tag == TAG_input || k->tag == TAG_button || k->tag == TAG_textarea) {
            const struct control *ctl = k->extra;
            if (ctl && ctl->kind != CTL_HIDDEN) {
                control_size(k, &w, &h);
                it = new_item(c, I_CONTROL);
                it->node = k;
                it->w = w;
                it->h = h;
                add_atom(c, ln, from, w + 4, h, k->tag == TAG_textarea ? 0 : h == 14 ? 2 : 8, st);
            }
        } else if (is_block(k)) {
            line_end(c, ln, 0);
            block_box(c, k, ln->flow, ln->x0, ln->width);
        } else if (st->display == D_INLINE_BLOCK) {
            inline_block(c, ln, k);
        } else {
            int left = length_px(st->margin[3], ln->width) + edge(st, 3, ln->width);
            int right = length_px(st->margin[1], ln->width) + edge(st, 1, ln->width);
            int bg = -1;
            if (st->has_bg) bg = c->l->n, new_item(c, I_RECT);
            if (left && ln->n) ln->x = sum(ln->x, left);
            inside(c, ln, k);
            ln->x = sum(ln->x, right);
            if (bg >= 0) {                      /* behind its text, once that is placed: see after_page */
                c->l->item[bg].node = k;
                c->l->item[bg].c = st->bg;
                c->l->item[bg].len = c->l->n;
                c->l->item[bg].sides = 255;
            }
        }
        c->link = link;
    }
}

/* ---- tables ---- */

struct cell { struct node *n; int row, col, cols, rows, from, to, h, bg, wanted; };

struct table {
    struct cell *cell;
    struct node *row_node[2048];
    int ncells, cap, ncols, nrows;
    int min[MAX_COLS], max[MAX_COLS], w[MAX_COLS];
};

static int span(const struct node *n, const char *name, int most)
{
    const char *v = node_attr(n, name);
    int k = v ? atoi(v) : 1;
    return k < 1 ? 1 : k > most ? most : k;
}

static void table_row(struct table *t, struct node *row, int *busy)
{
    struct node *k;
    int col = 0, i;
    if (t->nrows == 2048) return;
    t->row_node[t->nrows] = row;
    for (k = row->first; k; k = k->next) {
        struct cell *c;
        if (k->tag == TAG_NONE || k->style->display == D_NONE) continue;
        while (col < MAX_COLS && busy[col]) col++;
        if (col == MAX_COLS) break;
        if (t->ncells == t->cap) {
            t->cap = t->cap * 2 + 64;
            t->cell = realloc(t->cell, (size_t)t->cap * sizeof *t->cell);
            if (!t->cell) exit(1);
        }
        c = &t->cell[t->ncells++];
        memset(c, 0, sizeof *c);
        c->n = k;
        c->row = t->nrows;
        c->col = col;
        c->cols = span(k, "colspan", MAX_COLS - col);
        c->rows = span(k, "rowspan", 1000);
        for (i = 0; i < c->cols; i++) busy[col + i] = c->rows;
        col += c->cols;
        if (col > t->ncols) t->ncols = col;
    }
    for (i = 0; i < MAX_COLS; i++) if (busy[i]) busy[i]--;
    t->nrows++;
}

static struct table *table_read(struct node *n)
{
    struct table *t = calloc(1, sizeof *t);
    int busy[MAX_COLS] = { 0 }, i, k, wide;
    struct node *g, *r;

    if (!t) exit(1);
    for (g = n->first; g; g = g->next) {
        if (g->tag == TAG_NONE || !g->style) continue;
        if (g->style->display == D_ROW) table_row(t, g, busy);
        else if (g->style->display == D_ROW_GROUP) {
            for (r = g->first; r; r = r->next)
                if (r->tag != TAG_NONE && r->style->display == D_ROW) table_row(t, r, busy);
        }
    }
    for (wide = 1; wide <= t->ncols; wide++)    /* narrow cells first: wide ones only add what is missing */
        for (i = 0; i < t->ncells; i++) {
            struct cell *c = &t->cell[i];
            const struct style *st = c->n->style;
            int min, max, have_min = 0, have_max = 0, side = edge(st, 1, 0) + edge(st, 3, 0);
            if (c->cols != wide) continue;
            measure(c->n, &min, &max);
            if (st->space == WS_NOWRAP) min = max;
            if (!st->width.is_auto && !st->width.percent) max = st->width.v > min ? st->width.v : min;
            min = min + side < COL_MAX ? min + side : COL_MAX;
            max = max + side < COL_MAX ? max + side : COL_MAX;
            for (k = 0; k < wide; k++) have_min += t->min[c->col + k], have_max += t->max[c->col + k];
            for (k = 0; k < wide; k++) {
                if (min > have_min) t->min[c->col + k] += (min - have_min) / wide + (k < (min - have_min) % wide);
                if (max > have_max) t->max[c->col + k] += (max - have_max) / wide + (k < (max - have_max) % wide);
            }
        }
    for (i = 0; i < t->ncols; i++) if (t->max[i] < t->min[i]) t->max[i] = t->min[i];
    return t;
}

static void table_free(struct table *t)
{
    free(t->cell);
    free(t);
}

static void table_measure(struct node *n, int *min, int *max)
{
    struct table *t = table_read(n);
    int i;
    *min = *max = n->style->cell_spacing * (t->ncols + 1);
    for (i = 0; i < t->ncols; i++) *min += t->min[i], *max += t->max[i];
    if (!n->style->width.is_auto && !n->style->width.percent && n->style->width.v > *min) *min = *max = n->style->width.v;
    table_free(t);
}

static void table_widths(struct table *t, int room, int stretch)
{
    int i, min = 0, max = 0, left;
    for (i = 0; i < t->ncols; i++) min += t->min[i], max += t->max[i];
    left = room;
    if (room >= max) {                          /* all get what they like; the rest is shared if the width is given */
        for (i = 0; i < t->ncols; i++) left -= t->w[i] = t->max[i] + (stretch && max ? (int)((long long)(room - max) * t->max[i] / max) : 0);
        if (stretch && t->ncols) t->w[t->ncols - 1] += left;
        return;
    }
    if (room < min) room = min;
    left = room;
    for (i = 0; i < t->ncols; i++) left -= t->w[i] = t->min[i] + (max > min ? (int)((long long)(room - min) * (t->max[i] - t->min[i]) / (max - min)) : 0);
    for (i = 0; left > 0 && i < t->ncols; i++) if (t->w[i] < t->max[i]) t->w[i]++, left--;
}

static void table_box(struct ctx *c, struct node *n, struct flow *f, int x, int avail)
{
    const struct style *st = n->style;
    struct table *t;
    struct node *k;
    int gap = st->cell_spacing, side = edge(st, 1, avail) + edge(st, 3, avail), w, i, r, y0, bg = -1, top, min, max, measured = 0;
    int *row_y, given = !st->width.is_auto;

    for (k = n->first; k; k = k->next)
        if (k->tag != TAG_NONE && k->style->display == D_CAPTION) {
            if (!measured++) measure(n, &min, &max);
            block_box(c, k, f, x, max + side < avail ? max + side : avail);
        }
    t = table_read(n);
    add_margin(f, length_px(st->margin[0], avail));
    settle(f);
    w = given ? length_px(st->width, avail) : avail;
    table_widths(t, w - side - gap * (t->ncols + 1), given);
    for (w = side + gap * (t->ncols + 1), i = 0; i < t->ncols; i++) w += t->w[i];
    if (st->margin[1].is_auto && st->margin[3].is_auto && w < avail) x += (avail - w) / 2;
    else if (st->margin[3].is_auto && w < avail) x += avail - w;
    else if (n->parent && n->parent->style->align == ALIGN_CENTER && n->parent->tag == TAG_center && w < avail) x += (avail - w) / 2;
    else x = sum(x, length_px(st->margin[3], avail));
    y0 = f->y;
    if (st->has_bg) bg = c->l->n, new_item(c, I_RECT);
    f->y = sum(f->y, edge(st, 0, avail) + gap);
    row_y = malloc((size_t)(t->nrows + 1) * sizeof *row_y);
    if (!row_y) exit(1);
    for (i = r = 0; r < t->nrows; r++) {
        int row_bg = -1, h = 0, j;
        const struct style *rs = t->row_node[r]->style;
        row_y[r] = top = f->y;
        note_place(c, t->row_node[r], top);
        if (rs->has_bg) row_bg = c->l->n, new_item(c, I_RECT);
        for (; i < t->ncells && t->cell[i].row == r; i++) {
            struct cell *cell = &t->cell[i];
            const struct style *cs = cell->n->style;
            struct flow in = { 0, 0, 0 };
            int cx = x + edge(st, 3, avail) + gap, cw = gap * (cell->cols - 1);
            for (j = 0; j < cell->col; j++) cx += t->w[j] + gap;
            for (; j < cell->col + cell->cols; j++) cw += t->w[j];
            cell->bg = cs->has_bg ? c->l->n : -1;
            if (cs->has_bg) new_item(c, I_RECT);
            note_place(c, cell->n, top);
            in.y = top + edge(cs, 0, 0);
            cell->from = c->l->n;
            cell->wanted = cw;
            contents(c, cell->n, &in, cx + edge(cs, 3, 0), cw - edge(cs, 1, 0) - edge(cs, 3, 0));
            settle(&in);
            cell->to = c->l->n;
            cell->h = in.y + edge(cs, 2, 0) - top;
            if (!cs->height.is_auto && !cs->height.percent && cell->h < cs->height.v) {
                if (cell->rows == 1 && h < cs->height.v) h = cs->height.v;
            }
            if (cell->rows == 1 && cell->h > h) h = cell->h;
        }
        for (j = 0; j < i; j++) {               /* taller cells that end here */
            const struct cell *cell = &t->cell[j];
            if (cell->rows > 1 && (cell->row + cell->rows - 1 == r || (r == t->nrows - 1 && cell->row + cell->rows > r)) &&
                row_y[cell->row] + cell->h > top + h)
                h = row_y[cell->row] + cell->h - top;
        }
        f->y = sum(top, h + gap);
        if (row_bg >= 0) boundary(c, row_bg, rs, x + edge(st, 3, avail) + gap, top, w - side - 2 * gap, h);
    }
    row_y[t->nrows] = f->y;
    for (i = 0; i < t->ncells; i++) {           /* the heights are known now */
        struct cell *cell = &t->cell[i];
        const struct style *cs = cell->n->style;
        int last = cell->row + cell->rows < t->nrows ? cell->row + cell->rows : t->nrows, h = row_y[last] - gap - row_y[cell->row];
        int cx = x + edge(st, 3, avail) + gap, j, spare = h - cell->h;
        for (j = 0; j < cell->col; j++) cx += t->w[j] + gap;
        if (spare > 0 && cs->valign != V_TOP && cs->valign != V_BASELINE) shift(c->l, cell->from, cell->to, 0, cs->valign == V_BOTTOM ? spare : spare / 2);
        boundary(c, cell->bg, cs, cx, row_y[cell->row], cell->wanted, h);
    }
    f->y = sum(f->y, edge(st, 2, avail));
    boundary(c, bg, st, x, y0, w, f->y - y0);
    if (x + w > c->l->w) c->l->w = x + w;
    add_margin(f, length_px(st->margin[2], avail));
    free(row_y);
    table_free(t);
}

static void block_box(struct ctx *c, struct node *n, struct flow *f, int x, int avail)
{
    const struct style *st = n->style;
    int ml = length_px(st->margin[3], avail), mr = length_px(st->margin[1], avail), el = edge(st, 3, avail), er = edge(st, 1, avail);
    int w = avail - ml - mr - el - er, y0, bg = -1, tight_top, tight_bottom, given = 0;

    if (st->display == D_TABLE) {
        table_box(c, n, f, x, avail);
        return;
    }
    if (!st->width.is_auto) given = 1, w = length_px(st->width, avail);
    if (!st->max_width.is_auto && w > length_px(st->max_width, avail)) given = 1, w = length_px(st->max_width, avail);
    if (given) {
        int spare = avail - w - el - er - ml - mr;
        if (spare > 0 && st->margin[3].is_auto) ml += st->margin[1].is_auto ? spare / 2 : spare;
    }
    if (w < 1) w = 1;
    add_margin(f, length_px(st->margin[0], avail));
    tight_top = edge(st, 0, avail) || st->has_bg || st->border[3] || st->border[1];
    tight_bottom = edge(st, 2, avail) || st->has_bg || st->border[3] || st->border[1];
    if (tight_top) settle(f);
    y0 = f->y;
    if (st->has_bg) bg = c->l->n, new_item(c, I_RECT);
    f->y = sum(f->y, edge(st, 0, avail));
    if (st->display == D_LIST_ITEM) {
        c->marker.item = n;
        c->marker.x = x + ml + el;
        c->marker.number = c->number;
    }
    contents(c, n, f, sum(x, ml + el), w);
    if (st->display == D_LIST_ITEM && c->marker.item == n) {         /* an empty item */
        const struct font *font = font_of(st);
        settle(f);
        put_marker(c, f->y + font->ascent);
        f->y = sum(f->y, font->height);
    }
    if (tight_bottom) settle(f);
    f->y = sum(f->y, edge(st, 2, avail));
    if (!st->height.is_auto && !st->height.percent && f->y - y0 < st->height.v) {
        settle(f);
        f->y = sum(y0, st->height.v);
    }
    boundary(c, bg, st, x + ml, y0, w + el + er, f->y - y0);
    add_margin(f, length_px(st->margin[2], avail));
}

/* ---- widths that contents would like ---- */

struct run { int now, space, word, min, max; };

static void run_end(struct run *r)
{
    if (r->word > r->min) r->min = r->word;
    if (r->now > r->max) r->max = r->now;
    r->now = r->space = r->word = 0;
}

static void run_space(struct run *r, int w, int breaks)
{
    if (r->word && breaks) {
        if (r->word > r->min) r->min = r->word;
        r->word = 0;
    }
    if (r->now) r->space = w;
}

static void run_add(struct run *r, int w)
{
    r->now = sum(r->now, r->space + w);
    r->word = sum(r->word, w);
    r->space = 0;
}

static void measure_inside(struct node *n, struct run *r)
{
    struct node *k;
    for (k = n->first; k; k = k->next) {
        const struct style *st = k->style;
        int w, h, side;
        if (k->tag == TAG_NONE) {
            const struct font *f = font_of(n->style);
            const char *s = k->text, *end = s + k->len;
            int pre = n->style->space == WS_PRE || n->style->space == WS_PRE_WRAP, space = font_width(f, " ", 1);
            while (s < end) {
                const char *from = s;
                if (pre) {
                    while (s < end && *s != '\n') s++;
                    run_add(r, font_width(f, from, (int)(s - from)));
                    if (s < end) s++, run_end(r);
                } else if (isspace((unsigned char)*s)) {
                    while (s < end && isspace((unsigned char)*s)) s++;
                    run_space(r, space, n->style->space != WS_NOWRAP);
                } else {
                    while (s < end && !isspace((unsigned char)*s)) s++;
                    run_add(r, font_width(f, from, (int)(s - from)));
                }
            }
            continue;
        }
        if (st->display == D_NONE) continue;
        side = length_px(st->margin[1], 0) + length_px(st->margin[3], 0) + edge(st, 1, 0) + edge(st, 3, 0);
        if (k->tag == TAG_br) {
            run_end(r);
        } else if (k->tag == TAG_img) {
            const char *alt = node_attr(k, "alt");
            run_space(r, r->space, 1);
            if (picture_size(k, 0, &w, &h)) run_add(r, w + side);
            else if (alt) run_add(r, font_width(font_of(st), alt, -1));
        } else if (k->tag == TAG_input || k->tag == TAG_button || k->tag == TAG_textarea) {
            const struct control *ctl = k->extra;
            if (!ctl || ctl->kind == CTL_HIDDEN) continue;
            control_size(k, &w, &h);
            run_space(r, r->space, 1);
            run_add(r, w + 4);
        } else if (is_block(k) || st->display == D_INLINE_BLOCK) {
            int min, max;
            if (is_block(k)) run_end(r);
            measure(k, &min, &max);
            if (st->display == D_TABLE) side = edge(st, 1, 0) + edge(st, 3, 0);
            if (!st->width.is_auto && !st->width.percent) min = max = st->width.v;
            if (is_block(k)) {
                if (min + side > r->min) r->min = min + side;
                if (max + side > r->max) r->max = max + side;
            } else {
                run_space(r, r->space, 1);
                run_add(r, max + side);
                r->word = 0;
                if (min + side > r->min) r->min = min + side;
            }
        } else {
            run_add(r, side);
            measure_inside(k, r);
        }
    }
}

static void measure(struct node *n, int *min, int *max)
{
    struct run r;
    memset(&r, 0, sizeof r);
    if (n->style->display == D_TABLE) {
        table_measure(n, min, max);
        return;
    }
    measure_inside(n, &r);
    run_end(&r);
    *min = r.min;
    *max = r.max > r.min ? r.max : r.min;
}

/* ---- the page ---- */

/* Says that text was left out. */
static void incomplete(struct ctx *c, struct flow *f)
{
    static const char note[] = "[The page is too big: its rest is missing.]";
    struct item *it = new_item(c, I_TEXT);
    it->font = font_get(F_TEXT);
    it->text = note;
    it->len = (int)sizeof note - 1;
    it->w = font_width(it->font, note, -1);
    it->h = it->font->height;
    it->x = 8;
    it->y = f->y;
    f->y = sum(f->y, it->h);
}

/* The background of an inline element: a box behind each line of its text */
static void after_page(struct layout *l)
{
    int i, k, n = l->n;
    for (i = 0; i < n; i++) {
        struct item *it = &l->item[i];
        int first = 1;
        if (it->kind != I_RECT || it->sides != 255) continue;
        it->sides = 0;
        for (k = i + 1; k < it->len && k < n; k++) {
            const struct item *t = &l->item[k];
            if (t->kind != I_TEXT) continue;
            if (first) {
                it->x = t->x - 2;
                it->y = t->y;
                it->w = t->w + 4;
                it->h = t->h;
                first = 0;
            } else if (t->y < it->y + it->h && t->y + t->h > it->y && t->x >= it->x) {
                it->w = t->x + t->w + 2 - it->x;
            }                                   /* further lines stay without: rare */
        }
    }
}

struct layout *layout_page(struct document *d, int width)
{
    struct layout *l = calloc(1, sizeof *l);
    struct ctx c;
    struct flow f = { 0, 0, 0 };

    if (!l) exit(1);
    memset(&c, 0, sizeof c);
    c.l = l;
    l->bg = d->body->style->has_bg ? d->body->style->bg : d->html->style->has_bg ? d->html->style->bg : 0xffffff;
    block_box(&c, d->html, &f, 0, width);
    settle(&f);
    if (l->n >= ITEMS_MAX) incomplete(&c, &f);
    l->h = f.y;
    after_page(l);
    return l;
}

void layout_free(struct layout *l)
{
    if (!l) return;
    arena_free(&l->mem);
    free(l->item);
    free(l->place);
    free(l);
}

int layout_find(const struct layout *l, const char *id)
{
    int i;
    for (i = 0; i < l->nplaces; i++) {
        const char *v = node_attr(l->place[i].node, "id"), *name = node_attr(l->place[i].node, "name");
        if ((v && !strcmp(v, id)) || (name && !strcmp(name, id))) return l->place[i].y;
    }
    return -1;
}

const struct item *layout_at(const struct layout *l, int x, int y)
{
    int i;
    for (i = l->n - 1; i >= 0; i--) {
        const struct item *it = &l->item[i];
        if ((it->link || it->kind == I_CONTROL) && it->kind != I_RECT && rect_has(rect_make(it->x, it->y, it->w, it->h), x, y)) return it;
    }
    return NULL;
}

static void draw_control(const struct item *it, struct surf *s, struct rect r, int focused)
{
    const struct control *k = it->node->extra;
    const struct font *f = font_get(F_TEXT);
    const color line = focused ? RGB(0xd9, 0x6a, 0x29) : RGB(0x9a, 0xa0, 0xa6);
    struct rect old;

    if (k->kind == CTL_BUTTON) {
        const char *t = label_of(it->node, k);
        gfx_fill(s, r, RGB(0xe8, 0xea, 0xec));
        gfx_frame(s, r, line);
        gfx_text(s, f, r.x + (r.w - font_width(f, t, -1)) / 2, r.y + (r.h - f->height) / 2, t, -1, 0x1c1f22);
        return;
    }
    gfx_fill(s, r, 0xffffff);
    gfx_frame(s, r, line);
    if (k->kind == CTL_CHECK || k->kind == CTL_RADIO) {
        if (k->checked) gfx_fill(s, rect_make(r.x + 3, r.y + 3, r.w - 6, r.h - 6), RGB(0x1f, 0x5f, 0xa8));
        return;
    }
    old = surf_clip(s, rect_make(r.x + 5, r.y + 2, r.w - 10, r.h - 4));
    {
        int i, n = 0, x = r.x + 6, y = r.y + 4, w;
        char stars[64];
        const char *t = k->value.s ? k->value.s : "";
        if (k->kind == CTL_PASSWORD) {
            for (i = 0; t[i] && n < 63; i++) if ((t[i] & 0xc0) != 0x80) stars[n++] = '*';
            stars[n] = 0;
            t = stars;
        }
        w = font_width(f, t, -1);
        if (w > r.w - 14) x -= w - (r.w - 14);  /* the end is what one is typing */
        x = gfx_text(s, f, x, y, t, -1, 0x1c1f22);
        if (focused) gfx_fill(s, rect_make(x, y, 1, f->height), 0x1c1f22);
    }
    s->clip = old;
}

void layout_draw(const struct layout *l, struct surf *s, int dx, int dy, const struct node *focus)
{
    int i;
    gfx_fill(s, s->clip, l->bg);
    for (i = 0; i < l->n; i++) {
        const struct item *it = &l->item[i];
        struct rect r = rect_make(it->x + dx, it->y + dy, it->w, it->h);
        if (r.y >= s->clip.y + s->clip.h || r.y + r.h <= s->clip.y) continue;
        switch (it->kind) {
        case I_RECT: gfx_fill(s, r, it->c); break;
        case I_TEXT:
            gfx_text(s, it->font, r.x, r.y, it->text, it->len, it->c);
            if (it->underline) gfx_fill(s, rect_make(r.x, r.y + it->font->ascent + 1, r.w, 1), it->c);
            if (it->strike) gfx_fill(s, rect_make(r.x, r.y + it->font->ascent - 4, r.w, 1), it->c);
            break;
        case I_IMAGE: {
            const struct picture *p = it->node->extra;
            if (p && p->state == PIC_READY) {
                struct surf im;
                surf_init(&im, p->im.px, p->im.w, p->im.h, p->im.w);
                if (r.w == im.w && r.h == im.h) gfx_blit(s, r.x, r.y, &im, rect_make(0, 0, im.w, im.h));
                else gfx_scale(s, r, &im);
            } else {
                gfx_frame(s, r, RGB(0xc2, 0xc6, 0xca));
            }
            break;
        }
        default: draw_control(it, s, r, it->node == focus); break;
        }
    }
}

void layout_dump(const struct layout *l, struct text *out)
{
    static const char *const kinds[] = { "text", "rect", "image", "control" };
    int i;
    text_printf(out, "page %d %d #%06lx\n", l->w, l->h, (unsigned long)l->bg);
    for (i = 0; i < l->n; i++) {
        const struct item *it = &l->item[i];
        text_printf(out, "%s %d %d %d %d", kinds[it->kind], it->x, it->y, it->w, it->h);
        if (it->kind == I_TEXT) text_printf(out, " #%06lx h%d%s \"%.*s\"", (unsigned long)it->c, it->font->height, it->underline ? " u" : "", it->len > 900 ? 900 : it->len, it->text);
        else if (it->kind == I_RECT) text_printf(out, " #%06lx", (unsigned long)it->c);
        if (it->link) text_printf(out, " -> %.200s", node_attr(it->link, "href"));
        text_add(out, "\n", 1);
    }
}

/* ---- form fields ---- */

void layout_controls(struct document *d)
{
    struct node *n, *form;
    for (n = d->body; n; n = node_after(n, d->body)) {
        struct control *k;
        const char *type, *v;
        if (n->tag != TAG_input && n->tag != TAG_button && n->tag != TAG_textarea) continue;
        k = arena_get(&d->mem, sizeof *k);
        n->extra = k;
        for (form = n; form && form->tag != TAG_form; form = form->parent) {}
        k->form = form;
        type = node_attr(n, "type");
        v = node_attr(n, "value");
        if (n->tag == TAG_button) k->kind = CTL_BUTTON;
        else if (n->tag == TAG_textarea || !type) k->kind = CTL_TEXT;
        else if (!strcmp(type, "hidden")) k->kind = CTL_HIDDEN;
        else if (!strcmp(type, "password")) k->kind = CTL_PASSWORD;
        else if (!strcmp(type, "checkbox")) k->kind = CTL_CHECK;
        else if (!strcmp(type, "radio")) k->kind = CTL_RADIO;
        else if (!strcmp(type, "submit") || !strcmp(type, "button") || !strcmp(type, "reset") || !strcmp(type, "image")) k->kind = CTL_BUTTON;
        k->checked = node_attr(n, "checked") != NULL;
        if (n->tag == TAG_input) text_add(&k->value, v ? v : "", -1);
        else node_text(n, &k->value);
    }
}

void layout_controls_free(struct document *d)
{
    struct node *n;
    for (n = d->body; n; n = node_after(n, d->body))
        if (n->extra && (n->tag == TAG_input || n->tag == TAG_button || n->tag == TAG_textarea)) {
            text_free(&((struct control *)n->extra)->value);
            n->extra = NULL;
        }
}
