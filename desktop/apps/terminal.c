/* terminal [PROGRAM ARGS...]: a window with a shell in it, or another program. */
#include "../lib/ui.h"
#include "../lib/vt.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#define CW 8
#define CH 16
#define PAD 4
#define HISTORY 2000
#define OUT_MAX 65536                   /* answers to a program that does not read them */

#define BG RGB(0x16, 0x1b, 0x21)
#define FG RGB(0xdc, 0xdf, 0xe2)

static struct vt *vt;
static struct window *win;
static struct widget view;
static struct scrollbar *bar;
static int master;
static struct text out;                 /* typed or pasted, not yet taken by the program */
static long shown;                      /* number of the line at the top of the window */
static struct { long l; int c; } from, to;      /* selection, in the order of the mouse */
static int all_dirty, was_focused;
static color palette[256];

static void make_palette(void)
{
    static const color base[16] = {
        0x2e343c, 0xe0584f, 0x6cbf5b, 0xd9b44a, 0x5b9bdc, 0xb880d6, 0x4fb9b9, 0xc8ccd0,
        0x6b7580, 0xff7b72, 0x8fdc7c, 0xf2cf66, 0x82b8f2, 0xd3a4ec, 0x74d6d6, 0xffffff
    };
    int i;
    for (i = 0; i < 16; i++) palette[i] = base[i];
    for (i = 0; i < 216; i++) {
        int r = i / 36, g = i / 6 % 6, b = i % 6;
        palette[16 + i] = RGB(r ? 55 + r * 40 : 0, g ? 55 + g * 40 : 0, b ? 55 + b * 40 : 0);
    }
    for (i = 0; i < 24; i++) palette[232 + i] = RGB(8 + i * 10, 8 + i * 10, 8 + i * 10);
}

/* ---- selection ---- */

static void ordered(long *l0, int *c0, long *l1, int *c1)
{
    int turned = from.l > to.l || (from.l == to.l && from.c > to.c);
    *l0 = turned ? to.l : from.l;
    *c0 = turned ? to.c : from.c;
    *l1 = turned ? from.l : to.l;
    *c1 = turned ? from.c : to.c;
}

static int has_selection(void) { return from.l != to.l || from.c != to.c; }

static void unselect(void)
{
    if (has_selection()) all_dirty = 1, widget_dirty(&view);
    to = from;
}

static void copy_selection(void)
{
    struct text t = { NULL, 0, 0 };
    long l0, l1;
    int c0, c1;
    if (!has_selection()) return;
    ordered(&l0, &c0, &l1, &c1);
    vt_text(vt, l0, c0, l1, c1, &t);
    if (t.len) ui_copy(t.s, t.len);
    text_free(&t);
}

/* ---- drawing ---- */

static void colours(const struct vt_cell *c, int selected, int cursor, color *fg, color *bg)
{
    int f = c->fg;
    if ((c->attr & VT_BOLD) && f < 8) f += 8;
    *fg = c->attr & VT_FG ? palette[f] : FG;
    *bg = c->attr & VT_BG ? palette[c->bg] : BG;
    if (c->attr & VT_DIM) *fg = gfx_mix(*bg, *fg, 150);
    if (!!(c->attr & VT_REVERSE) != cursor) {
        color t = *fg;
        *fg = *bg;
        *bg = t;
    }
    if (selected) *bg = RGB(0x35, 0x52, 0x74), *fg = 0xffffff;
}

static void draw_row(struct surf *s, int row)
{
    static const struct vt_cell none;
    long n = shown + row, l0, l1;
    const struct vt_line *l = vt_line(vt, n);
    int c0, c1, x, y = view.r.y + PAD + row * CH, len = l ? l->n : 0;
    int cursor = n == vt->top + vt->cy && !vt->cursor_hidden ? (vt->cx < vt->cols ? vt->cx : vt->cols - 1) : -1;
    int s0 = 0, s1 = 0;                 /* selected columns */

    if (has_selection()) {
        ordered(&l0, &c0, &l1, &c1);
        if (n >= l0 && n <= l1) {
            s0 = n == l0 ? c0 : 0;
            s1 = n == l1 ? c1 : vt->cols;
        }
    }
    if (len > vt->cols) len = vt->cols;
    while (len > 0 && !l->cell[len - 1].ch && !l->cell[len - 1].attr) len--;
    if (cursor >= len) len = cursor + 1;
    if (s1 > len) len = s1;
    for (x = 0; x < len;) {
        const struct vt_cell *c = l && x < l->n ? &l->cell[x] : &none;
        color fg, bg;
        int px = view.r.x + PAD + x * CW;
        int box = x == cursor && !win->focused;
        colours(c, x >= s0 && x < s1, x == cursor && win->focused, &fg, &bg);
        if (c->ch > ' ') {
            const struct font *f = font_get(c->attr & VT_BOLD ? F_MONO_BOLD : F_MONO);
            gfx_glyph_on(s, font_glyph(f, c->ch), CH, px, y, fg, bg);
            x++;
        } else {                        /* a run of blanks at once */
            int e = x + 1;
            while (e < len && e != cursor && x != cursor && e != s0 && e != s1) {
                const struct vt_cell *d = l && e < l->n ? &l->cell[e] : &none;
                if (d->ch > ' ' || d->attr != c->attr || d->bg != c->bg || d->fg != c->fg) break;
                e++;
            }
            gfx_fill(s, rect_make(px, y, (e - x) * CW, CH), bg);
            x = e;
        }
        if (c->attr & VT_UNDERLINE) gfx_fill(s, rect_make(px, y + CH - 2, view.r.x + PAD + x * CW - px, 1), fg);
        if (box) gfx_frame(s, rect_make(px, y, CW, CH), FG);
    }
    gfx_fill(s, rect_make(view.r.x + PAD + len * CW, y, view.r.w - PAD - len * CW, CH), BG);
}

static void draw(struct widget *w, struct surf *s)
{
    int row, first = -1, last = -1;

    if (all_dirty || w->full || shown != vt->top || was_focused != win->focused) {
        struct rect r = w->r;
        gfx_fill(s, rect_make(r.x, r.y, r.w, PAD), BG);
        gfx_fill(s, rect_make(r.x, r.y, PAD, r.h), BG);
        gfx_fill(s, rect_make(r.x, r.y + PAD + vt->rows * CH, r.w, r.h - PAD - vt->rows * CH), BG);
        for (row = 0; row < vt->rows; row++) draw_row(s, row);
    } else {
        for (row = 0; row < vt->rows; row++) {
            if (!vt->dirty[row]) continue;
            draw_row(s, row);
            if (first < 0) first = row;
            last = row;
        }
        w->drawn = first < 0 ? rect_make(0, 0, 0, 0) : rect_make(w->r.x, w->r.y + PAD + first * CH, w->r.w, (last - first + 1) * CH);
    }
    memset(vt->dirty, 0, (size_t)vt->rows);
    all_dirty = 0;
    was_focused = win->focused;
}

static void show(long line)             /* scroll so that this one is at the top */
{
    if (line > vt->top) line = vt->top;
    if (line < vt->top - vt->kept) line = vt->top - vt->kept;
    if (line != shown) all_dirty = 1;
    shown = line;
    scrollbar_set(bar, vt->kept + vt->rows, vt->rows, (int)(shown - (vt->top - vt->kept)));
    widget_dirty(&view);
}

static void bar_moved(struct scrollbar *b) { show(vt->top - vt->kept + b->pos); }

/* ---- the program ---- */

static void flush_out(void);

static void master_ready(int fd, int revents, void *data)
{
    char b[4096];
    int total = 0, at_end = shown == vt->top;
    (void)data;

    if (revents & POLLOUT) flush_out();
    if (!(revents & ~POLLOUT)) return;
    while (total < 16384) {             /* then paint; the rest comes in the next round */
        long n = (long)read(fd, b, sizeof b);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno == EAGAIN) break;
        if (n <= 0) {
            ui_quit(0);                 /* the program has gone */
            break;
        }
        vt_write(vt, b, (int)n);
        total += (int)n;
    }
    if (vt->reply.len) {
        if (out.len < OUT_MAX) text_add(&out, vt->reply.s, vt->reply.len);
        vt->reply.len = 0;
        flush_out();
    }
    if (vt->title_changed) {
        vt->title_changed = 0;
        ui_title(win, *vt->title ? vt->title : "Terminal");
    }
    vt->moved = 0;
    show(at_end ? vt->top : shown);
}

static void flush_out(void)
{
    while (out.len) {
        long n = (long)write(master, out.s, (size_t)out.len);
        if (n <= 0) break;
        out.len -= (int)n;
        memmove(out.s, out.s + n, (size_t)out.len);
    }
    ui_watch(master, POLLIN | (out.len ? POLLOUT : 0), master_ready, NULL);
}

static void send(const char *s, int len)
{
    text_add(&out, s, len);
    flush_out();
}

/* ---- input ---- */

static void paste(struct widget *w, const char *s, int len)
{
    int i;
    (void)w;
    if (vt->paste_marks) text_add(&out, "\033[200~", 6);
    for (i = 0; i < len; i++) {
        if (vt->paste_marks && s[i] == '\033') continue;    /* it could be the mark of the end */
        text_add(&out, s[i] == '\n' ? "\r" : &s[i], 1);
    }
    if (vt->paste_marks) text_add(&out, "\033[201~", 6);
    flush_out();
}

static int key(struct widget *w, const struct key *k)
{
    char b[16];
    int n;

    if ((k->mods & MOD_CTRL) && (k->mods & MOD_SHIFT) && (k->ch == 'c' || k->ch == 'v')) {
        if (k->ch == 'c') copy_selection();
        else ui_paste(w);
        return 1;
    }
    if (k->mods & MOD_SHIFT) {
        if (k->usage == K_PGUP) { show(shown - vt->rows + 1); return 1; }
        if (k->usage == K_PGDN) { show(shown + vt->rows - 1); return 1; }
        if (k->usage == K_INSERT) { ui_paste(w); return 1; }
    }
    n = vt_key(vt, k->usage, k->ch, k->mods, b);
    if (n) {
        unselect();
        show(vt->top);
        send(b, n);
    }
    return 1;
}

static int is_word(long l, int c)
{
    const struct vt_line *v = vt_line(vt, l);
    unsigned ch = v && c >= 0 && c < v->n ? v->cell[c].ch : 0;
    return ch > ' ' && !(ch < 128 && strchr("\"'`()[]{}<>|;,&", (int)ch));
}

static void chosen(int item, void *arg)
{
    (void)arg;
    if (item == 1) copy_selection();
    else if (item == 2) ui_paste(&view);
    else if (item == 4) {
        vt_clear_history(vt);
        show(vt->top);
        all_dirty = 1;
    }
}

static void mouse(struct widget *w, const struct mouse *m)
{
    int c = (m->x - PAD + CW / 2) / CW, row = m->y < PAD ? -1 : (m->y - PAD) / CH;

    if (m->kind == M_WHEEL) {
        if (vt->alternate) {            /* no history there: move the cursor of the program */
            int i;
            char b[16];
            for (i = 0; i < 3; i++) send(b, vt_key(vt, m->wheel > 0 ? K_UP : K_DOWN, 0, 0, b));
        } else {
            show(shown - 3 * m->wheel);
        }
        return;
    }
    if (m->kind == M_DOWN && m->button == 1) {
        ui_popup(win, w->r.x + m->x, w->r.y + m->y, "Copy=ctrl+shift+C|Paste=ctrl+shift+V|-|Clear history", chosen, NULL);
        return;
    }
    if (m->kind == M_DOWN && m->button == 2) {
        ui_paste(w);
        return;
    }
    if (!(m->kind == M_DOWN || (m->kind == M_MOVE && (m->held & 1)))) return;
    if (m->kind == M_MOVE && row < 0) show(shown - 1);
    if (m->kind == M_MOVE && row >= vt->rows) show(shown + 1);
    if (row < 0) row = 0;
    if (row >= vt->rows) row = vt->rows - 1;
    if (c < 0) c = 0;
    if (c > vt->cols) c = vt->cols;
    to.l = shown + row;
    to.c = c;
    if (m->kind == M_DOWN && !(m->mods & MOD_SHIFT)) from = to;
    if (m->clicks == 2) {               /* a word */
        int a = (m->x - PAD) / CW, b = a;
        while (is_word(to.l, a - 1)) a--;
        while (is_word(to.l, b)) b++;
        from.c = a;
        to.c = b;
    }
    all_dirty = 1;
    widget_dirty(w);
}

static void describe(struct widget *w, struct text *t)
{
    int i;
    text_printf(t, "  terminal %d %d %d %d\n  cursor %d %d of %d %d\n", w->r.x, w->r.y, w->r.w, w->r.h, vt->cx, vt->cy, vt->cols, vt->rows);
    for (i = 0; i < vt->rows; i++) {
        struct text l = { NULL, 0, 0 };
        vt_text(vt, shown + i, 0, shown + i, vt->cols, &l);
        if (l.len) text_printf(t, "  line \"%s\" %d %d %d %d\n", l.s, w->r.x + PAD, w->r.y + PAD + i * CH, vt->cols * CW, CH);
        text_free(&l);
    }
}

static void layout(struct window *w)
{
    struct winsize ws;
    int cols, rows;

    view.r = rect_make(0, 0, w->w - SCROLLBAR_W, w->h);
    bar->w.r = rect_make(w->w - SCROLLBAR_W, 0, SCROLLBAR_W, w->h);
    cols = (view.r.w - 2 * PAD) / CW;
    rows = (view.r.h - 2 * PAD) / CH;
    all_dirty = 1;
    if (cols != vt->cols || rows != vt->rows) {
        vt_resize(vt, cols, rows);
        memset(&ws, 0, sizeof ws);
        ws.ws_col = (unsigned short)vt->cols;
        ws.ws_row = (unsigned short)vt->rows;
        ioctl(master, TIOCSWINSZ, &ws);
    }
    show(vt->top);
}

static void start(char **argv)
{
    static const unsigned size[2] = { 80, 25 };
    static char *shell[] = { (char *)"sh", NULL };
    int fds[2], sig;
    pid_t pid;

    if (openpty_n2d(fds, size) < 0) {
        fprintf(stderr, "terminal: %s\n", strerror(errno));
        exit(1);
    }
    master = fds[0];
    pid = fork();
    if (pid < 0) {
        fprintf(stderr, "terminal: %s\n", strerror(errno));
        exit(1);
    }
    if (pid == 0) {
        for (sig = 1; sig < 32; sig++) signal(sig, SIG_DFL);
        close(master);
        tty_control(fds[1], 1);
        dup2(fds[1], 0);
        dup2(fds[1], 1);
        dup2(fds[1], 2);
        if (fds[1] > 2) close(fds[1]);
        setenv("TERM", "vt100", 1);
        if (!argv[0]) argv = shell;
        execvp(argv[0], argv);
        printf("%s: %s\n", argv[0], strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    close(fds[1]);
    fcntl(master, F_SETFL, O_NONBLOCK);
    fcntl(master, F_SETFD, FD_CLOEXEC);
}

int main(int argc, char **argv)
{
    (void)argc;
    make_palette();
    vt = vt_new(80, 25, HISTORY);
    if (!vt) return 1;
    start(argv + 1);
    ui_min_size(20 * CW, 4 * CH);
    win = ui_window(argv[1] ? argv[1] : "Terminal", 80 * CW + 2 * PAD + SCROLLBAR_W, 25 * CH + 2 * PAD, 0);
    bar = ui_scrollbar(win, bar_moved);
    view.draw = draw;
    view.key = key;
    view.mouse = mouse;
    view.paste = paste;
    view.describe = describe;
    view.focusable = 1;
    widget_add(win, &view);
    widget_focus(&view);
    win->layout = layout;
    ui_watch(master, POLLIN, master_ready, NULL);
    return ui_run();
}
