/* editor [FILE]: the text editor, in a window. */
#include "../lib/doc.h"
#include "../lib/ui.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CW 8
#define CH 16
#define STATUS_H 22
#define MAX_COLS 512
#define GUTTER_BG RGB(0xec, 0xee, 0xef)

static struct doc *doc;
static struct window *win;
static struct widget view, status;
static struct scrollbar *bar;
static int top, left;                   /* first line and column shown */
static int rows, cols, gutter;          /* gutter: width in characters */
static struct doc_cell *shown;          /* what is on the screen: rows * (gutter + cols) */
static int *shown_len, shown_cursor;
static char needle[128];
static const char *note = "";           /* in the status line, until the next key */
static char note_text[300];
static void (*after_save)(void);

static const color kind_color[T_COUNT] = {
    UI_FG, RGB(0x8a, 0x2a, 0x9b), RGB(0x1f, 0x5f, 0xa8), RGB(0xa8, 0x4c, 0x1a), RGB(0x0b, 0x7a, 0x75), RGB(0x6b, 0x7f, 0x6b),
    RGB(0x9a, 0x6b, 0x00)
};

/* ---- showing ---- */

static void say(const char *s)
{
    if (s != note_text) snprintf(note_text, sizeof note_text, "%s", s);
    note = note_text;
    widget_dirty(&status);
}

static void set_title(void)
{
    char t[300];
    const char *name = strrchr(doc->path, '/');
    snprintf(t, sizeof t, "%s%.80s - Editor", doc_modified(doc) ? "* " : "", *doc->path ? (name ? name + 1 : doc->path) : "Unnamed");
    ui_title(win, t);
}

/* After anything that may have changed the text, the cursor or the window */
static void refresh(int follow)
{
    int line, col, lines = buf_lines(doc->b), digits = 3, k;
    for (k = lines; k >= 1000; k /= 10) digits++;
    if (digits + 2 != gutter) {
        gutter = digits + 2;
        view.full = 1;
    }
    cols = (view.r.w / CW - gutter) < 1 ? 1 : view.r.w / CW - gutter;
    if (cols > MAX_COLS) cols = MAX_COLS;
    if (follow) {
        doc_where(doc, doc->at, &line, &col);
        if (line < top) top = line;
        if (line >= top + rows) top = line - rows + 1;
        if (col < left) left = col > 8 ? col - 8 : 0;
        if (col >= left + cols) left = col - cols + 9;
    }
    scrollbar_set(bar, lines + rows - 1, rows, top);
    top = bar->pos;
    set_title();
    widget_dirty(&view);
    widget_dirty(&status);
}

static void draw_row(struct surf *s, int row, const struct doc_cell *c, int n, int cursor)
{
    const struct font *f = font_get(F_MONO);
    int x, y = view.r.y + row * CH, end = view.r.x + view.r.w;
    for (x = 0; x < n;) {
        int px = view.r.x + x * CW, e = x + 1;
        color bg = x < gutter ? GUTTER_BG : c[x].selected ? UI_SELECT : UI_PAPER;
        if (c[x].ch != ' ') {
            gfx_glyph_on(s, font_glyph(f, c[x].ch), CH, px, y, x < gutter ? UI_DIM : kind_color[c[x].kind], bg);
        } else {
            while (e < n && c[e].ch == ' ' && c[e].selected == c[x].selected && e != gutter) e++;
            gfx_fill(s, rect_make(px, y, (e - x) * CW, CH), bg);
        }
        x = e;
    }
    gfx_fill(s, rect_make(view.r.x + n * CW, y, end - view.r.x - n * CW, CH), UI_PAPER);
    if (cursor >= 0) gfx_fill(s, rect_make(view.r.x + (gutter + cursor) * CW, y, 2, CH), win->focus == &view && win->focused ? UI_ACCENT : UI_LINE);
}

/* Only rows that look different are painted again. */
static void draw(struct widget *w, struct surf *s)
{
    static struct doc_cell c[MAX_COLS + 16];
    int row, line, col, first = -1, last = -1, width = MAX_COLS + 16, cursor_state;

    doc_where(doc, doc->at, &line, &col);
    cursor_state = (line - top) * 4096 + col - left + (win->focus == w && win->focused ? 1 << 30 : 0);
    for (row = 0; row < rows; row++) {
        char number[16];
        int i, n = gutter, here = top + row == line && col >= left && col < left + cols ? col - left : -1, was;
        struct doc_cell *old = shown + row * width;
        if (top + row < buf_lines(doc->b)) snprintf(number, sizeof number, "%*d ", gutter - 1, top + row + 1);
        else snprintf(number, sizeof number, "%*s", gutter, "");
        for (i = 0; i < gutter; i++) {
            c[i].ch = (unsigned char)number[i];
            c[i].kind = c[i].selected = 0;
        }
        n += doc_cells(doc, top + row, left, c + gutter, cols);
        was = shown_cursor >= 0 && (shown_cursor & 0x3fffffff) / 4096 == row;
        if (!w->full && n == shown_len[row] && !memcmp(c, old, (size_t)n * sizeof *c) &&
            (cursor_state == shown_cursor || (!was && here < 0)))
            continue;
        memcpy(old, c, (size_t)n * sizeof *c);
        shown_len[row] = n;
        draw_row(s, row, c, n, here);
        if (first < 0) first = row;
        last = row;
    }
    shown_cursor = line >= top && line < top + rows && col >= left ? cursor_state : -1;
    if (w->full) {
        gfx_fill(s, rect_make(w->r.x, w->r.y + rows * CH, gutter * CW, w->r.h - rows * CH), GUTTER_BG);
        gfx_fill(s, rect_make(w->r.x + gutter * CW, w->r.y + rows * CH, w->r.w - gutter * CW, w->r.h - rows * CH), UI_PAPER);
    } else {
        w->drawn = first < 0 ? rect_make(0, 0, 0, 0) : rect_make(w->r.x, w->r.y + first * CH, w->r.w, (last - first + 1) * CH);
    }
}

static void draw_status(struct widget *w, struct surf *s)
{
    static const char *const langs[] = { "Text", "C", "Script" };
    const struct font *f = font_get(F_SMALL);
    char t[100];
    int line, col, y = w->r.y + (w->r.h - f->height) / 2 + 1, x;
    doc_where(doc, doc->at, &line, &col);
    gfx_fill(s, w->r, UI_BG);
    gfx_fill(s, rect_make(w->r.x, w->r.y, w->r.w, 1), UI_LINE);
    snprintf(t, sizeof t, "Line %d, column %d    %s", line + 1, col + 1, langs[doc->lang]);
    x = w->r.x + w->r.w - 10 - font_width(f, t, -1);
    gfx_text(s, f, x, y, t, -1, UI_DIM);
    surf_clip(s, rect_make(w->r.x, w->r.y, x - 10 - w->r.x, w->r.h));
    gfx_text(s, f, w->r.x + 8, y, *note ? note : doc->path, -1, UI_FG);
}

/* ---- files ---- */

static void open_file(const char *path)
{
    int r = doc_load(doc, path);
    if (r < 0) {
        snprintf(note_text, sizeof note_text, "%.200s: %s", path, strerror(errno));
        say(note_text);
        return;
    }
    say(doc_rescued(doc) ? "There is a text that was not saved, in this name with .rescue~" : r ? "New file" : "");
    top = left = 0;
    view.full = 1;
    refresh(1);
}

static void save(void);

static void save_as(struct window *w, const char *path)
{
    (void)w;
    if (!*path) return;
    if (doc_set_path(doc, path) < 0) {
        snprintf(note_text, sizeof note_text, "Not saved: %s", strerror(errno));
        say(note_text);
        return;
    }
    view.full = 1;
    save();
}

static void write_file(void);

static void overwrite(struct window *w, int answer)
{
    (void)w;
    if (answer == 0) write_file();
    else say("Not saved");
}

static void save(void)
{
    if (!*doc->path) ui_prompt(win, "Save as:", "", save_as);
    else if (doc_replaced(doc)) ui_ask(win, "The file on the disk is another one now. Replace it?", "Replace|Cancel", overwrite);
    else write_file();
}

static void write_file(void)
{
    void (*next)(void) = after_save;
    after_save = NULL;
    if (doc_save(doc) < 0) {
        snprintf(note_text, sizeof note_text, "Not saved: %s", strerror(errno));
        say(note_text);
        return;
    }
    say("Saved");
    refresh(0);
    if (next) next();
}

static void (*going_to)(void);          /* what would lose the changes */

static void unsaved(struct window *w, int answer)
{
    (void)w;
    if (answer == 0) {
        after_save = going_to;
        save();
    } else if (answer == 1) {
        going_to();
    }
}

static void leave(void (*next)(void))
{
    going_to = next;
    after_save = NULL;
    if (doc_modified(doc)) ui_ask(win, "The text has changes that are not saved.", "Save|Discard|Cancel", unsaved);
    else next();
}

static void opened(struct window *w, const char *path)
{
    (void)w;
    if (*path) open_file(path);
}

static void do_open(void)
{
    char dir[256];
    char *slash;
    snprintf(dir, sizeof dir, "%s", doc->path);
    slash = strrchr(dir, '/');
    if (slash) slash[1] = 0;
    else *dir = 0;
    ui_prompt(win, "Open:", dir, opened);
}

static void do_new(void)
{
    struct doc *old = doc;
    doc = doc_new();
    doc_free(old);
    top = left = 0;
    view.full = 1;
    say("");
    refresh(1);
}

static int given_up;                    /* the user does not want the changes */

static void do_quit(void)
{
    given_up = 1;
    ui_quit(0);
}

static void rescue(void)                /* at exit: the desktop has ended, or the memory */
{
    if (!given_up) doc_rescue(doc);
}

/* ---- commands ---- */

static void find(int back)
{
    if (!*needle) return;
    if (!doc_find(doc, needle, back)) {
        snprintf(note_text, sizeof note_text, "Not found: %s", needle);
        say(note_text);
    }
    refresh(1);
}

static void found(struct window *w, const char *s)
{
    (void)w;
    snprintf(needle, sizeof needle, "%s", s);
    find(0);
}

static void line_given(struct window *w, const char *s)
{
    (void)w;
    doc_move(doc, buf_line_start(doc->b, atoi(s) - 1), 0);
    refresh(1);
}

static void copy(int cut)
{
    struct text t = { NULL, 0, 0 };
    int from, to;
    doc_selection(doc, &from, &to);
    if (from == to) return;
    doc_get(doc, from, to, &t);
    if (t.len > WM_MAX_PAYLOAD) say("Too much to copy");
    else {
        ui_copy(t.s, t.len);
        if (cut) doc_insert(doc, "", 0);
    }
    text_free(&t);
}

static const char *const menus[] = {
    "File|New=ctrl+N|Open...=ctrl+O|Save=ctrl+S|Save as...|-|Quit=ctrl+Q",
    "Edit|Undo=ctrl+Z|Redo=ctrl+Y|-|Cut=ctrl+X|Copy=ctrl+C|Paste=ctrl+V|-|Select all=ctrl+A",
    "Search|Find...=ctrl+F|Find next=F3|Find previous=shift+F3|-|Go to line...=ctrl+G"
};
enum { NEW = 1, OPEN, SAVE, SAVE_AS, QUIT = 6, UNDO = 101, REDO, CUT = 104, COPY, PASTE, ALL = 108, FIND = 201, NEXT, PREVIOUS, LINE = 205 };

static void command(int id, void *arg)      /* arg: not NULL for the Edit menu by itself */
{
    if (arg) id += 100;
    note = "";
    switch (id) {
    case NEW: leave(do_new); return;
    case OPEN: leave(do_open); return;
    case SAVE: after_save = NULL; save(); return;
    case SAVE_AS: after_save = NULL; ui_prompt(win, "Save as:", doc->path, save_as); return;
    case QUIT: leave(do_quit); return;
    case UNDO: doc_undo(doc); break;
    case REDO: doc_redo(doc); break;
    case CUT: case COPY: copy(id == CUT); break;
    case PASTE: ui_paste(&view); return;
    case ALL: doc_key(doc, 0, 'a', MOD_CTRL, 1); refresh(0); return;
    case FIND: ui_prompt(win, "Find:", needle, found); return;
    case NEXT: case PREVIOUS: find(id == PREVIOUS); return;
    case LINE: ui_prompt(win, "Go to line:", "", line_given); return;
    default: return;
    }
    refresh(1);
}

static int window_key(struct window *w, const struct key *k)
{
    static const struct { char ch; short id; } keys[] = {
        { 'n', NEW }, { 'o', OPEN }, { 's', SAVE }, { 'q', QUIT }, { 'x', CUT }, { 'c', COPY }, { 'v', PASTE }, { 'f', FIND }, { 'g', LINE }
    };
    unsigned i;
    (void)w;
    if (k->usage == K_F3) {
        command(k->mods & MOD_SHIFT ? PREVIOUS : NEXT, NULL);
        return 1;
    }
    if (!(k->mods & MOD_CTRL)) return 0;
    for (i = 0; i < sizeof keys / sizeof *keys; i++)
        if (k->ch == (unsigned char)keys[i].ch) {
            command(keys[i].id, NULL);
            return 1;
        }
    return 0;
}

static int key(struct widget *w, const struct key *k)
{
    (void)w;
    if (!doc_key(doc, k->usage, k->ch, k->mods, rows - 1)) return 0;
    note = "";
    refresh(!((k->mods & MOD_CTRL) && k->ch == 'a'));
    return 1;
}

static void paste(struct widget *w, const char *s, int len)
{
    (void)w;
    doc_insert(doc, s, len);
    refresh(1);
}

static void mouse(struct widget *w, const struct mouse *m)
{
    int line = top + (m->y < 0 ? -1 : m->y / CH), col = left + (m->x + CW / 2) / CW - gutter;
    (void)w;
    if (m->kind == M_WHEEL) {
        top -= 3 * m->wheel;
        if (top < 0) top = 0;
        refresh(0);
        return;
    }
    if (m->kind == M_DOWN && m->button == 1) {
        ui_popup(win, w->r.x + m->x, w->r.y + m->y, strchr(menus[1], '|') + 1, command, &view);
        return;
    }
    if (m->kind != M_DOWN && !(m->kind == M_MOVE && (m->held & 1))) return;
    if (line >= buf_lines(doc->b)) line = buf_lines(doc->b) - 1;
    if (line < 0) line = 0;
    doc_move(doc, doc_place(doc, line, col < 0 ? 0 : col), m->kind == M_MOVE || (m->mods & MOD_SHIFT));
    if (m->clicks == 2) {
        doc_key(doc, K_LEFT, 0, MOD_CTRL, 1);
        doc_key(doc, K_RIGHT, 0, MOD_CTRL | MOD_SHIFT, 1);
    }
    refresh(1);
}

static void bar_moved(struct scrollbar *b)
{
    top = b->pos;
    refresh(0);
}

static void describe(struct widget *w, struct text *t)
{
    int i, line, col, from, to;
    doc_where(doc, doc->at, &line, &col);
    doc_selection(doc, &from, &to);
    text_printf(t, "  text %d %d %d %d%s\n  cursor line %d column %d selected %d\n", w->r.x, w->r.y, w->r.w, w->r.h,
                doc_modified(doc) ? " modified" : "", line + 1, col + 1, to - from);
    for (i = top; i < top + rows && i < buf_lines(doc->b); i++) {
        text_printf(t, "  line \"");
        doc_get(doc, buf_line_start(doc->b, i), buf_line_end(doc->b, i), t);
        text_printf(t, "\" %d %d %d %d\n", w->r.x + gutter * CW, w->r.y + (i - top) * CH, cols * CW, CH);
    }
    text_printf(t, "  status \"%s\" %d %d %d %d\n", *note ? note : doc->path, status.r.x, status.r.y, status.r.w, status.r.h);
}

static void layout(struct window *w)
{
    int h = w->h - MENUBAR_H - STATUS_H, width = MAX_COLS + 16;
    view.r = rect_make(0, MENUBAR_H, w->w - SCROLLBAR_W, h);
    bar->w.r = rect_make(w->w - SCROLLBAR_W, MENUBAR_H, SCROLLBAR_W, h);
    status.r = rect_make(0, w->h - STATUS_H, w->w, STATUS_H);
    rows = h / CH > 0 ? h / CH : 1;
    free(shown);
    free(shown_len);
    shown = calloc((size_t)rows * (size_t)width, sizeof *shown);
    shown_len = calloc((size_t)rows, sizeof *shown_len);
    if (!shown || !shown_len) exit(1);
    view.full = 1;
    refresh(1);
}

static void closing(struct window *w)
{
    (void)w;
    leave(do_quit);
}

int main(int argc, char **argv)
{
    doc = doc_new();
    ui_min_size(300, 160);
    win = ui_window("Editor", 720, 540, 0);
    ui_menubar(win, menus, 3, command, NULL);
    bar = ui_scrollbar(win, bar_moved);
    view.draw = draw;
    view.key = key;
    view.mouse = mouse;
    view.paste = paste;
    view.describe = describe;
    view.focusable = 1;
    widget_add(win, &view);
    status.draw = draw_status;
    widget_add(win, &status);
    widget_focus(&view);
    win->layout = layout;
    win->key = window_key;
    win->close = closing;
    ui_layout(win);
    atexit(rescue);
    if (argc > 1) open_file(argv[1]);
    return ui_run();
}
