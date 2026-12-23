#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *make(size_t size)
{
    void *p = calloc(1, size);
    if (!p) {
        fprintf(stderr, "out of memory\n");
        exit(1);
    }
    return p;
}

static char *copy(const char *s)
{
    char *p = make(strlen(s) + 1);
    return strcpy(p, s);
}

static void where(struct widget *w, struct text *out, const char *kind, const char *text)
{
    text_printf(out, "  %s \"%.200s\" %d %d %d %d%s\n", kind, text, w->r.x, w->r.y, w->r.w, w->r.h,
                w->win->focus == w ? " focused" : "");
}

/* ---- label ---- */

static void label_draw(struct widget *w, struct surf *s)
{
    struct label *l = (struct label *)w;
    int x = w->r.x + (l->right ? w->r.w - font_width(l->font, l->text, -1) : 0);
    gfx_fill(s, w->r, w->win->bg);
    gfx_text_on(s, l->font, x, w->r.y + (w->r.h - l->font->height) / 2, l->text, -1, l->fg, w->win->bg);
}

static void label_describe(struct widget *w, struct text *out) { where(w, out, "label", ((struct label *)w)->text); }

struct label *ui_label(struct window *win, const char *text)
{
    struct label *l = make(sizeof *l);
    l->w.draw = label_draw;
    l->w.describe = label_describe;
    l->text = copy(text);
    l->font = font_get(F_TEXT);
    l->fg = UI_FG;
    widget_add(win, &l->w);
    return l;
}

void label_set(struct label *l, const char *text)
{
    if (!strcmp(l->text, text)) return;
    free(l->text);
    l->text = copy(text);
    widget_dirty(&l->w);
}

/* ---- button ---- */

static void button_draw(struct widget *w, struct surf *s)
{
    struct button *b = (struct button *)w;
    const struct font *f = font_get(F_TEXT);
    color bg = b->down ? RGB(0xcf, 0xd4, 0xd9) : RGB(0xfa, 0xfa, 0xf9);
    gfx_fill(s, w->r, bg);
    gfx_frame(s, w->r, w->win->focus == w ? UI_ACCENT : UI_LINE);
    gfx_text_on(s, f, w->r.x + (w->r.w - font_width(f, b->text, -1)) / 2, w->r.y + (w->r.h - f->height) / 2, b->text, -1,
                b->disabled ? UI_LINE : UI_FG, bg);
}

static void button_mouse(struct widget *w, const struct mouse *m)
{
    struct button *b = (struct button *)w;
    int in = m->x >= 0 && m->y >= 0 && m->x < w->r.w && m->y < w->r.h, was = b->down;
    if (b->disabled) return;
    if (m->kind == M_DOWN && m->button == 0) b->down = 1;
    else if (m->kind == M_MOVE && (m->held & 1)) b->down = in;
    else if (m->kind == M_UP && m->button == 0) b->down = 0;
    if (b->down != was) widget_dirty(w);
    if (m->kind == M_UP && was && in) b->click(b->arg);
}

static int button_key(struct widget *w, const struct key *k)
{
    struct button *b = (struct button *)w;
    if ((k->ch != ' ' && k->ch != '\n') || k->down != 1 || b->disabled) return 0;
    b->click(b->arg);
    return 1;
}

static void button_describe(struct widget *w, struct text *out)
{
    struct button *b = (struct button *)w;
    where(w, out, b->disabled ? "disabled" : "button", b->text);
}

struct button *ui_button(struct window *win, const char *text, void (*click)(void *data), void *arg)
{
    struct button *b = make(sizeof *b);
    b->w.draw = button_draw;
    b->w.mouse = button_mouse;
    b->w.key = button_key;
    b->w.describe = button_describe;
    b->w.focusable = 1;
    b->text = copy(text);
    b->click = click;
    b->arg = arg;
    widget_add(win, &b->w);
    return b;
}

void button_enable(struct button *b, int on)
{
    if (b->disabled == !on) return;
    b->disabled = !on;
    b->w.focusable = on;
    widget_dirty(&b->w);
}

/* ---- text field ---- */

#define FIELD_PAD 5

static int field_x(const struct field *f, int at) { return font_width(font_get(F_TEXT), f->s, at); }

static void field_draw(struct widget *w, struct surf *s)
{
    struct field *f = (struct field *)w;
    const struct font *font = font_get(F_TEXT);
    int on = w->win->focus == w, y = w->r.y + (w->r.h - font->height) / 2, x, cx = field_x(f, f->at);
    int room = w->r.w - 2 * FIELD_PAD - 1, lo = f->at < f->mark ? f->at : f->mark, hi = f->at + f->mark - lo;

    if (cx - f->scroll > room) f->scroll = cx - room;
    if (cx < f->scroll) f->scroll = cx;
    gfx_fill(s, w->r, UI_PAPER);
    gfx_frame(s, w->r, on ? UI_ACCENT : UI_LINE);
    surf_clip(s, rect_make(w->r.x + FIELD_PAD, w->r.y + 1, room + 1, w->r.h - 2));
    x = w->r.x + FIELD_PAD - f->scroll;
    if (on && hi > lo) {
        int a = field_x(f, lo), b = field_x(f, hi);
        gfx_fill(s, rect_make(x + a, y, b - a, font->height), UI_SELECT);
    }
    gfx_text(s, font, x, y, f->s, f->len, UI_FG);
    if (on && w->win->focused) gfx_fill(s, rect_make(x + cx, y, 1, font->height), UI_FG);
}

static void field_cut(struct field *f)      /* remove the selection */
{
    int lo = f->at < f->mark ? f->at : f->mark, hi = f->at + f->mark - lo;
    memmove(f->s + lo, f->s + hi, (size_t)(f->len - hi + 1));
    f->len -= hi - lo;
    f->at = f->mark = lo;
}

static void field_insert(struct field *f, const char *s, int len)
{
    int i;
    field_cut(f);
    if (f->len + len + 1 > f->cap) {
        char *p = realloc(f->s, (size_t)(f->cap = (f->len + len + 1) * 2));
        if (!p) exit(1);
        f->s = p;
    }
    memmove(f->s + f->at + len, f->s + f->at, (size_t)(f->len - f->at + 1));
    memcpy(f->s + f->at, s, (size_t)len);
    for (i = 0; i < len; i++)
        if ((unsigned char)f->s[f->at + i] < ' ') f->s[f->at + i] = ' ';
    f->len += len;
    f->at = f->mark = f->at + len;
    widget_dirty(&f->w);
}

static int field_next(const struct field *f, int at)
{
    int used;
    if (at >= f->len) return at;
    utf8_next(f->s + at, f->len - at, &used);
    return at + used;
}

static int field_key(struct widget *w, const struct key *k)
{
    struct field *f = (struct field *)w;
    int at = f->at, keep = k->mods & MOD_SHIFT;
    char b[4];

    if (k->mods & MOD_ALT) return 0;
    if (k->mods & MOD_CTRL) {
        int lo = f->at < f->mark ? f->at : f->mark, hi = f->at + f->mark - lo;
        switch (k->ch) {
        case 'a': f->mark = 0; f->at = f->len; break;
        case 'x': ui_copy(f->s + lo, hi - lo); field_cut(f); break;
        case 'c': ui_copy(f->s + lo, hi - lo); break;
        case 'v': ui_paste(w); break;
        default: return f->special ? f->special(f, k) : 0;
        }
        widget_dirty(w);
        return 1;
    }
    switch (k->usage) {
    case K_LEFT: at = f->at != f->mark && !keep ? (f->at < f->mark ? f->at : f->mark) : utf8_prev(f->s, f->at); break;
    case K_RIGHT: at = f->at != f->mark && !keep ? (f->at > f->mark ? f->at : f->mark) : field_next(f, f->at); break;
    case K_HOME: at = 0; break;
    case K_END: at = f->len; break;
    case K_BACKSPACE:
    case K_DELETE:
        if (f->at == f->mark) f->mark = k->usage == K_DELETE ? field_next(f, f->at) : utf8_prev(f->s, f->at);
        field_cut(f);
        widget_dirty(w);
        return 1;
    default:
        if (k->ch == '\n' && f->enter) {
            f->enter(f);
            return 1;
        }
        if (f->special && f->special(f, k)) return 1;
        if (k->ch < ' ') return 0;
        field_insert(f, b, utf8_put(b, k->ch));
        return 1;
    }
    f->at = at;
    if (!keep) f->mark = at;
    widget_dirty(w);
    return 1;
}

static void field_mouse(struct widget *w, const struct mouse *m)
{
    struct field *f = (struct field *)w;
    if (m->kind != M_DOWN && !(m->kind == M_MOVE && (m->held & 1))) return;
    if (m->clicks == 2) {
        f->mark = 0;
        f->at = f->len;
    } else {
        int x = m->x - FIELD_PAD + f->scroll;
        f->at = x > 0 ? font_fit(font_get(F_TEXT), f->s, f->len, x + 3) : 0;
        if (m->kind == M_DOWN && !(m->mods & MOD_SHIFT)) f->mark = f->at;
    }
    widget_dirty(w);
}

static void field_paste(struct widget *w, const char *s, int len)
{
    while (len > 0 && s[len - 1] == '\n') len--;
    field_insert((struct field *)w, s, len);
}

static void field_describe(struct widget *w, struct text *out) { where(w, out, "field", ((struct field *)w)->s); }

struct field *ui_field(struct window *win, void (*enter)(struct field *f))
{
    struct field *f = make(sizeof *f);
    f->w.draw = field_draw;
    f->w.key = field_key;
    f->w.mouse = field_mouse;
    f->w.paste = field_paste;
    f->w.describe = field_describe;
    f->w.focusable = 1;
    f->s = make((size_t)(f->cap = 64));
    f->enter = enter;
    widget_add(win, &f->w);
    return f;
}

void field_set(struct field *f, const char *s)
{
    f->mark = 0;
    f->at = f->len;
    field_insert(f, s, (int)strlen(s));
    f->mark = 0;
    f->scroll = 0;
}

/* ---- scroll bar ---- */

/* The thumb: its place and length in the bar */
static void thumb(const struct scrollbar *b, int *at, int *len)
{
    int room = b->w.r.h, range = b->total - b->page;
    *len = b->total > 0 ? (int)((long long)room * b->page / b->total) : room;
    if (*len < 24) *len = 24;
    if (*len > room || range <= 0) *len = room;
    *at = range > 0 ? (int)((long long)(room - *len) * b->pos / range) : 0;
}

static void scrollbar_draw(struct widget *w, struct surf *s)
{
    struct scrollbar *b = (struct scrollbar *)w;
    int at, len;
    thumb(b, &at, &len);
    gfx_fill(s, w->r, RGB(0xe4, 0xe6, 0xe8));
    if (len < w->r.h) gfx_fill(s, rect_make(w->r.x + 3, w->r.y + at + 1, w->r.w - 6, len - 2), RGB(0x9a, 0xa3, 0xac));
}

static void scroll_to(struct scrollbar *b, int pos)
{
    int old = b->pos;
    scrollbar_set(b, b->total, b->page, pos);
    if (b->pos != old && b->moved) b->moved(b);
}

static void scrollbar_mouse(struct widget *w, const struct mouse *m)
{
    struct scrollbar *b = (struct scrollbar *)w;
    int at, len, range = b->total - b->page;
    thumb(b, &at, &len);
    if (m->kind == M_DOWN) {
        b->grab = -1;
        if (m->y < at) scroll_to(b, b->pos - b->page);
        else if (m->y >= at + len) scroll_to(b, b->pos + b->page);
        else b->grab = m->y - at;
    } else if (m->kind == M_MOVE && (m->held & 1) && b->grab >= 0 && len < w->r.h) {
        scroll_to(b, (int)((long long)(m->y - b->grab) * range / (w->r.h - len)));
    }
}

struct scrollbar *ui_scrollbar(struct window *win, void (*moved)(struct scrollbar *b))
{
    struct scrollbar *b = make(sizeof *b);
    b->w.draw = scrollbar_draw;
    b->w.mouse = scrollbar_mouse;
    b->moved = moved;
    widget_add(win, &b->w);
    return b;
}

void scrollbar_set(struct scrollbar *b, int total, int page, int pos)
{
    if (pos > total - page) pos = total - page;
    if (pos < 0) pos = 0;
    if (total == b->total && page == b->page && pos == b->pos) return;
    b->total = total;
    b->page = page;
    b->pos = pos;
    widget_dirty(&b->w);
}

/* ---- list ---- */

#define ROW_H 22

static int list_rows(const struct list *l) { return l->w.r.h / ROW_H; }

static void list_draw(struct widget *w, struct surf *s)
{
    struct list *l = (struct list *)w;
    const struct font *f = font_get(F_TEXT);
    int i, c, n = list_rows(l) + 1;

    for (i = l->top; i < l->top + n; i++) {
        struct rect r = rect_make(w->r.x, w->r.y + (i - l->top) * ROW_H, w->r.w, ROW_H);
        color bg = i < l->count && i == l->selected ? UI_SELECT : UI_PAPER;
        gfx_fill(s, r, bg);
        if (i >= l->count) continue;
        for (c = 0; c < 6; c++) {
            const char *t = l->cell(l, i, c);
            int x = l->columns[c];
            if (!t) break;
            x = x < 0 ? r.x - x - font_width(f, t, -1) : r.x + x;
            gfx_text_on(s, f, x, r.y + (ROW_H - f->height) / 2, t, -1, c ? UI_DIM : UI_FG, bg);
        }
    }
}

static void list_moved(struct scrollbar *b)
{
    struct list *l = b->w.data;
    l->top = b->pos;
    widget_dirty(&l->w);
}

void list_update(struct list *l, int count)
{
    l->count = count;
    if (l->selected >= count) l->selected = count - 1;
    scrollbar_set(l->bar, count, list_rows(l), l->top);
    l->top = l->bar->pos;
    widget_dirty(&l->w);
}

void list_place(struct list *l, struct rect r)
{
    l->bar->w.r = rect_make(r.x + r.w - SCROLLBAR_W, r.y, SCROLLBAR_W, r.h);
    r.w -= SCROLLBAR_W;
    l->w.r = r;
    list_update(l, l->count);
}

void list_select(struct list *l, int i)
{
    int rows = list_rows(l);
    if (i >= l->count) i = l->count - 1;
    if (i < 0) i = l->count ? 0 : -1;
    if (i == l->selected) return;
    l->selected = i;
    if (i >= 0 && i < l->top) l->top = i;
    if (i >= l->top + rows) l->top = i - rows + 1;
    list_update(l, l->count);
    if (l->moved) l->moved(l);
}

static int list_key(struct widget *w, const struct key *k)
{
    struct list *l = (struct list *)w;
    int page = list_rows(l) - 1, i;
    switch (k->usage) {
    case K_UP: list_select(l, l->selected - 1); return 1;
    case K_DOWN: list_select(l, l->selected + 1); return 1;
    case K_PGUP: list_select(l, l->selected - page); return 1;
    case K_PGDN: list_select(l, l->selected + page); return 1;
    case K_HOME: list_select(l, 0); return 1;
    case K_END: list_select(l, l->count - 1); return 1;
    default: break;
    }
    if (k->ch == '\n') {
        if (l->selected >= 0 && l->chosen) l->chosen(l, l->selected);
        return 1;
    }
    if (k->ch > ' ' && k->ch < 127 && !(k->mods & (MOD_CTRL | MOD_ALT))) {  /* to the next with that initial */
        for (i = 1; i <= l->count; i++) {
            int at = (l->selected + i) % l->count, c = (unsigned char)l->cell(l, at, 0)[0];
            if ((c | 32) == ((int)k->ch | 32)) {
                list_select(l, at);
                return 1;
            }
        }
    }
    return 0;
}

static void list_mouse(struct widget *w, const struct mouse *m)
{
    struct list *l = (struct list *)w;
    int i = l->top + m->y / ROW_H;
    if (m->kind == M_WHEEL) {
        scroll_to(l->bar, l->bar->pos - 3 * m->wheel);
    } else if (m->kind == M_DOWN && m->button == 0 && i < l->count) {
        list_select(l, i);
        if (m->clicks == 2 && l->chosen) l->chosen(l, i);
    }
}

static void list_describe(struct widget *w, struct text *out)
{
    struct list *l = (struct list *)w;
    int i;
    text_printf(out, "  list %d %d %d %d%s\n", w->r.x, w->r.y, w->r.w, w->r.h, w->win->focus == w ? " focused" : "");
    for (i = l->top; i < l->count && i < l->top + list_rows(l); i++)
        text_printf(out, "    row \"%.200s\" %d %d %d %d%s\n", l->cell(l, i, 0), w->r.x, w->r.y + (i - l->top) * ROW_H, w->r.w,
                    ROW_H, i == l->selected ? " selected" : "");
}

struct list *ui_list(struct window *win)
{
    struct list *l = make(sizeof *l);
    l->w.draw = list_draw;
    l->w.key = list_key;
    l->w.mouse = list_mouse;
    l->w.describe = list_describe;
    l->w.focusable = 1;
    l->selected = -1;
    l->columns[0] = 8;
    l->bar = ui_scrollbar(win, list_moved);
    l->bar->w.data = l;
    widget_add(win, &l->w);
    return l;
}

/* ---- menus ---- */

#define ITEM_H 24
#define RULE_H 9
#define MAX_ITEMS 24

struct popup {
    struct widget w;
    struct { char *text, *hint; int y; } item[MAX_ITEMS];   /* text NULL: a line */
    char *names;
    int count, hot;
    void (*fn)(int item, void *arg);
    void *arg;
    int menu;                   /* of the menu bar, or -1 */
};

static void popup_draw(struct widget *w, struct surf *s)
{
    struct popup *p = (struct popup *)w;
    const struct font *f = font_get(F_TEXT), *small = font_get(F_SMALL);
    int i;
    gfx_fill(s, w->r, UI_PAPER);
    gfx_frame(s, w->r, UI_DIM);
    for (i = 0; i < p->count; i++) {
        int y = w->r.y + p->item[i].y;
        color fg = i == p->hot ? 0xffffff : UI_FG;
        if (!p->item[i].text) {
            gfx_fill(s, rect_make(w->r.x + 6, y + RULE_H / 2, w->r.w - 12, 1), UI_LINE);
            continue;
        }
        if (i == p->hot) gfx_fill(s, rect_make(w->r.x + 1, y, w->r.w - 2, ITEM_H), UI_ACCENT);
        gfx_text(s, f, w->r.x + 12, y + (ITEM_H - f->height) / 2, p->item[i].text, -1, fg);
        gfx_text(s, small, w->r.x + w->r.w - 10 - font_width(small, p->item[i].hint, -1), y + (ITEM_H - small->height) / 2,
                 p->item[i].hint, -1, i == p->hot ? 0xffffff : UI_DIM);
    }
}

static int popup_at(struct popup *p, int x, int y)
{
    int i;
    if (x < 0 || x >= p->w.r.w) return -1;
    for (i = 0; i < p->count; i++)
        if (p->item[i].text && y >= p->item[i].y && y < p->item[i].y + ITEM_H) return i;
    return -1;
}

void ui_popup_close(struct window *win)
{
    struct popup *p = win->popup;
    if (!p) return;
    win->popup = NULL;
    widget_remove(&p->w);
    free(p->names);
    free(p);
    if (win->menubar) {
        win->menubar->open = -1;
        widget_dirty(&win->menubar->w);
    }
}

static void popup_choose(struct window *win, int i)
{
    struct popup *p = win->popup;
    void (*fn)(int, void *) = p->fn;
    void *arg = p->arg;
    int id = i + 1 + (p->menu >= 0 ? p->menu * 100 : 0);
    ui_popup_close(win);
    fn(id, arg);
}

static void popup_mouse(struct widget *w, const struct mouse *m)
{
    struct popup *p = (struct popup *)w;
    int i = popup_at(p, m->x, m->y);
    if (m->kind == M_LEAVE) i = -1;
    if (i != p->hot) {
        p->hot = i;
        widget_dirty(w);
    }
    if (m->kind == M_UP && i >= 0) popup_choose(w->win, i);
}

static void popup_describe(struct widget *w, struct text *out)
{
    struct popup *p = (struct popup *)w;
    int i;
    for (i = 0; i < p->count; i++)
        if (p->item[i].text)
            text_printf(out, "  item \"%s\" %d %d %d %d%s\n", p->item[i].text, w->r.x, w->r.y + p->item[i].y, w->r.w, ITEM_H,
                        i == p->hot ? " hot" : "");
}

void ui_popup(struct window *win, int x, int y, const char *items, void (*fn)(int item, void *arg), void *arg)
{
    struct popup *p;
    const struct font *f = font_get(F_TEXT), *small = font_get(F_SMALL);
    char *s, *next;
    int width = 0, h = 4;

    ui_popup_close(win);
    p = make(sizeof *p);
    p->names = copy(items);
    for (s = p->names; s && p->count < MAX_ITEMS; s = next, p->count++) {
        char *eq;
        int n;
        next = strchr(s, '|');
        if (next) *next++ = 0;
        p->item[p->count].y = h;
        if (!strcmp(s, "-")) {
            h += RULE_H;
            continue;
        }
        p->item[p->count].text = s;
        eq = strchr(s, '=');
        if (eq) *eq = 0;
        p->item[p->count].hint = eq ? eq + 1 : "";
        n = font_width(f, s, -1) + font_width(small, p->item[p->count].hint, -1);
        if (n > width) width = n;
        h += ITEM_H;
    }
    width += 44;
    h += 4;
    if (x + width > win->w) x = win->w - width;
    if (y + h > win->h) y = win->h - h;
    p->w.r = rect_make(x < 0 ? 0 : x, y < 0 ? 0 : y, width, h);
    p->w.draw = popup_draw;
    p->w.mouse = popup_mouse;
    p->w.describe = popup_describe;
    p->fn = fn;
    p->arg = arg;
    p->hot = -1;
    p->menu = -1;
    widget_add(win, &p->w);
    win->popup = p;
}

/* Room of title i in the bar */
static struct rect title_rect(struct menubar *b, int i)
{
    const struct font *f = font_get(F_TEXT);
    int k, x = b->w.r.x + 4;
    for (k = 0;; k++) {
        int w = font_width(f, b->menus[k], (int)strcspn(b->menus[k], "|")) + 18;
        if (k == i) return rect_make(x, b->w.r.y, w, b->w.r.h);
        x += w;
    }
}

static void menubar_draw(struct widget *w, struct surf *s)
{
    struct menubar *b = (struct menubar *)w;
    const struct font *f = font_get(F_TEXT);
    int i;
    gfx_fill(s, w->r, UI_BG);
    gfx_fill(s, rect_make(w->r.x, w->r.y + w->r.h - 1, w->r.w, 1), UI_LINE);
    for (i = 0; i < b->count; i++) {
        struct rect r = title_rect(b, i);
        if (i == b->open) gfx_fill(s, r, UI_ACCENT);
        gfx_text(s, f, r.x + 9, r.y + (r.h - f->height) / 2, b->menus[i], (int)strcspn(b->menus[i], "|"),
                 i == b->open ? 0xffffff : UI_FG);
    }
}

static void menubar_show(struct menubar *b, int i)
{
    struct rect r = title_rect(b, i);
    ui_popup(b->w.win, r.x, r.y + r.h, strchr(b->menus[i], '|') + 1, b->fn, b->arg);
    b->w.win->popup->menu = i;
    b->open = i;
    widget_dirty(&b->w);
}

static void menubar_mouse(struct widget *w, const struct mouse *m)
{
    struct menubar *b = (struct menubar *)w;
    struct popup *p = w->win->popup;
    int i, x = m->x + w->r.x, y = m->y + w->r.y;

    for (i = 0; i < b->count; i++)
        if (rect_has(title_rect(b, i), x, y)) break;
    if (i < b->count) {
        if (m->kind == M_DOWN) {
            if (b->open == i) ui_popup_close(w->win);
            else menubar_show(b, i);
        } else if (m->kind == M_MOVE && b->open >= 0 && b->open != i) {
            menubar_show(b, i);
        }
        return;
    }
    if (p && (m->held || m->kind == M_UP)) {        /* pressed on the title and dragged into the menu */
        struct mouse in = *m;
        in.x = x - p->w.r.x;
        in.y = y - p->w.r.y;
        popup_mouse(&p->w, &in);
    }
}

static void menubar_describe(struct widget *w, struct text *out)
{
    struct menubar *b = (struct menubar *)w;
    int i;
    for (i = 0; i < b->count; i++) {
        struct rect r = title_rect(b, i);
        text_printf(out, "  menu \"%.*s\" %d %d %d %d\n", (int)strcspn(b->menus[i], "|"), b->menus[i], r.x, r.y, r.w, r.h);
    }
}

struct menubar *ui_menubar(struct window *win, const char *const *menus, int count, void (*fn)(int id, void *arg), void *arg)
{
    struct menubar *b = make(sizeof *b);
    b->w.draw = menubar_draw;
    b->w.mouse = menubar_mouse;
    b->w.describe = menubar_describe;
    b->menus = menus;
    b->count = count;
    b->open = -1;
    b->fn = fn;
    b->arg = arg;
    win->menubar = b;
    widget_add(win, &b->w);
    return b;
}

/* Called by the loop (ui.c) before anything else sees a key; 1 if an open menu took it. */
int popup_key(struct window *win, const struct key *k);
int popup_key(struct window *win, const struct key *k)
{
    struct popup *p = win->popup;
    struct menubar *b = win->menubar;
    int i, step;

    if (!p) {
        if (!b || k->usage != 0x43) return 0;       /* F10 */
        menubar_show(b, 0);
        return 1;
    }
    switch (k->usage) {
    case K_ESC: ui_popup_close(win); break;
    case K_UP:
    case K_DOWN:
        step = k->usage == K_UP ? p->count - 1 : 1;
        i = p->hot < 0 ? (step == 1 ? p->count - 1 : 0) : p->hot;
        do i = (i + step) % p->count; while (!p->item[i].text);
        p->hot = i;
        widget_dirty(&p->w);
        break;
    case K_LEFT: if (p->menu >= 0) menubar_show(b, (p->menu + b->count - 1) % b->count); break;
    case K_RIGHT: if (p->menu >= 0) menubar_show(b, (p->menu + 1) % b->count); break;
    case K_ENTER: if (p->hot >= 0) popup_choose(win, p->hot); break;
    default: break;
    }
    return 1;
}

/* ---- questions ---- */

struct prompt {
    struct widget w;                    /* the strip, with the question */
    char *question;
    struct field *field;
    struct button *button[4];
    int buttons;
    struct widget *before;              /* had the focus */
    void (*text)(struct window *win, const char *answer);
    void (*choice)(struct window *win, int answer);
};

static void prompt_draw(struct widget *w, struct surf *s)
{
    struct prompt *p = (struct prompt *)w;
    const struct font *f = font_get(F_BOLD);
    const color bg = RGB(0xfb, 0xee, 0xd5);
    gfx_fill(s, w->r, bg);
    gfx_fill(s, rect_make(w->r.x, w->r.y, w->r.w, 1), UI_ACCENT);
    gfx_text_on(s, f, w->r.x + 10, w->r.y + (w->r.h - f->height) / 2, p->question, -1, UI_FG, bg);
}

static void prompt_describe(struct widget *w, struct text *out) { where(w, out, "question", ((struct prompt *)w)->question); }

/* The strip is always at the bottom: called after every layout. */
void prompt_place(struct window *win);
void prompt_place(struct window *win)
{
    struct prompt *p = win->prompt;
    int i, x, y = win->h - PROMPT_H;
    if (!p) return;
    p->w.r = rect_make(0, y, win->w, PROMPT_H);
    if (p->field) {
        x = 20 + font_width(font_get(F_BOLD), p->question, -1);
        p->field->w.r = rect_make(x, y + 5, win->w - x - 10, PROMPT_H - 10);
    }
    x = win->w - 10;
    for (i = p->buttons - 1; i >= 0; i--) {
        int w = font_width(font_get(F_TEXT), p->button[i]->text, -1) + 24;
        x -= w;
        p->button[i]->w.r = rect_make(x, y + 5, w, PROMPT_H - 10);
        x -= 8;
    }
}

static void prompt_end(struct window *win)
{
    struct prompt *p = win->prompt;
    int i;
    win->prompt = NULL;
    widget_remove(&p->w);
    if (p->field) {
        widget_remove(&p->field->w);
        free(p->field->s);
        free(p->field);
    }
    for (i = 0; i < p->buttons; i++) {
        widget_remove(&p->button[i]->w);
        free(p->button[i]->text);
        free(p->button[i]);
    }
    if (p->before) widget_focus(p->before);
    free(p->question);
    free(p);
}

static void prompt_enter(struct field *f)
{
    struct window *win = f->w.win;
    void (*fn)(struct window *, const char *) = win->prompt->text;
    char *answer = copy(f->s);
    prompt_end(win);
    fn(win, answer);
    free(answer);
}

static void answered(struct window *win, int i)
{
    void (*fn)(struct window *, int) = win->prompt->choice;
    prompt_end(win);
    if (fn) fn(win, i);
}

static void prompt_click(void *arg)
{
    struct button *b = arg;
    struct window *win = b->w.win;
    int i;
    for (i = 0; win->prompt->button[i] != b; i++) {}
    answered(win, i);
}

int prompt_key(struct window *win, const struct key *k);
int prompt_key(struct window *win, const struct key *k)
{
    struct prompt *p = win->prompt;
    if (!p) return 0;
    if (k->usage == K_ESC) {
        if (p->field) prompt_end(win);
        else answered(win, p->buttons - 1);
        return 1;
    }
    if (p->field && win->focus != &p->field->w) widget_focus(&p->field->w);
    if (p->buttons && (k->usage == K_TAB || k->usage == K_LEFT || k->usage == K_RIGHT)) {
        int i, step = k->usage == K_LEFT ? p->buttons - 1 : 1;
        for (i = 0; i < p->buttons && win->focus != &p->button[i]->w; i++) {}
        widget_focus(&p->button[(i + step) % p->buttons]->w);
        return 1;
    }
    return 0;
}

static struct prompt *prompt_new(struct window *win, const char *question)
{
    struct prompt *p = make(sizeof *p);
    if (win->prompt) prompt_end(win);
    p->question = copy(question);
    p->before = win->focus;
    p->w.draw = prompt_draw;
    p->w.describe = prompt_describe;
    win->prompt = p;
    widget_add(win, &p->w);
    return p;
}

void ui_prompt(struct window *win, const char *question, const char *preset, void (*fn)(struct window *win, const char *answer))
{
    struct prompt *p = prompt_new(win, question);
    p->text = fn;
    p->field = ui_field(win, prompt_enter);
    prompt_place(win);
    field_set(p->field, preset ? preset : "");
    widget_focus(&p->field->w);
}

void ui_ask(struct window *win, const char *question, const char *buttons, void (*fn)(struct window *win, int answer))
{
    struct prompt *p = prompt_new(win, question);
    char *names = copy(buttons), *s, *next;
    p->choice = fn;
    for (s = names; s && p->buttons < 4; s = next) {
        struct button *b;
        next = strchr(s, '|');
        if (next) *next++ = 0;
        b = ui_button(win, s, prompt_click, NULL);
        b->arg = b;
        p->button[p->buttons++] = b;
    }
    free(names);
    prompt_place(win);
    widget_focus(&p->button[0]->w);
}
