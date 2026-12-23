/* Windows on the screen: stacking, damage and painting.
 *
 * There is no second copy of the screen: the machine shows the framebuffer as
 * of the last "present", so half-painted states are never seen. Every damaged
 * rectangle is given to the topmost thing in it, and what that does not cover
 * to the next one below, so no pixel is painted twice. */
#include "wm.h"

#include <string.h>

#define MAX_DAMAGE 24

struct win *stack[MAX_WINDOWS];
int nstack;
int pointer_x, pointer_y;
struct stats stats;

static struct rect dmg[MAX_DAMAGE];
static int ndmg;

#define TITLE_ON RGB(0x2f, 0x5d, 0x8a)
#define TITLE_OFF RGB(0x5b, 0x67, 0x73)
#define EDGE_ON RGB(0x1c, 0x3a, 0x57)
#define EDGE_OFF RGB(0x3c, 0x45, 0x4e)

/* ---- pointer ---- */

static const char *const arrow[] = {
    "X           ",
    "XX          ",
    "X.X         ",
    "X..X        ",
    "X...X       ",
    "X....X      ",
    "X.....X     ",
    "X......X    ",
    "X.......X   ",
    "X........X  ",
    "X.....XXXXX ",
    "X..X..X     ",
    "X.X X..X    ",
    "XX  X..X    ",
    "X    X..X   ",
    "     X..X   ",
    "      XX    "
};
#define ARROW_W 12
#define ARROW_H ((int)(sizeof arrow / sizeof *arrow))

static struct rect pointer_rect(void) { return rect_make(pointer_x, pointer_y, ARROW_W, ARROW_H); }

static void pointer_draw(void)
{
    int x, y;
    for (y = 0; y < ARROW_H; y++)
        for (x = 0; x < ARROW_W; x++) {
            char c = arrow[y][x];
            if (c != ' ' && rect_has(screen.clip, pointer_x + x, pointer_y + y))
                screen.px[(pointer_y + y) * screen.stride + pointer_x + x] = c == 'X' ? 0 : 0xffffff;
        }
}

void pointer_move(int x, int y)
{
    if (x == pointer_x && y == pointer_y) return;
    damage(pointer_rect());
    pointer_x = x;
    pointer_y = y;
    damage(pointer_rect());
}

/* ---- damage ---- */

static int area(struct rect r) { return r.w * r.h; }

void damage(struct rect r)
{
    int i;
    r = rect_and(r, rect_make(0, 0, screen.w, screen.h));
    if (rect_empty(r)) return;
    for (i = 0; i < ndmg; i++) {        /* join when that paints little more */
        struct rect u = rect_or(dmg[i], r);
        if (area(u) <= area(dmg[i]) + area(r) + 256 || (ndmg == MAX_DAMAGE && i == MAX_DAMAGE - 1)) {
            dmg[i] = dmg[--ndmg];
            damage(u);                  /* it may now touch others */
            return;
        }
    }
    dmg[ndmg++] = r;
}

int damaged(void) { return ndmg > 0; }

/* ---- windows ---- */

struct rect outer(const struct win *w)
{
    if (w->flags & WIN_FULLSCREEN) return rect_make(0, 0, screen.w, screen.h);
    return rect_make(w->r.x - 1, w->r.y - TITLE_H, w->r.w + 2, w->r.h + TITLE_H + 1);
}

struct rect work_area(void) { return rect_make(0, 0, screen.w, screen.h - PANEL_H); }

void win_damage_title(struct win *w)
{
    struct rect o = outer(w);
    if (!w->hidden && !(w->flags & WIN_FULLSCREEN)) damage(rect_make(o.x, o.y, o.w, TITLE_H));
}

void win_raise(struct win *w)
{
    int i;
    for (i = 0; stack[i] != w; i++) {}
    if (i == nstack - 1) return;
    memmove(&stack[i], &stack[i + 1], (size_t)(nstack - 1 - i) * sizeof *stack);
    stack[nstack - 1] = w;
    if (!w->hidden) damage(outer(w));
}

void win_place(struct win *w, struct rect r)
{
    if (!w->hidden) damage(outer(w));
    w->r = r;
    if (!w->hidden) damage(outer(w));
}

/* From the right: close, maximize, minimize */
static struct rect button_rect(const struct win *w, int n)
{
    return rect_make(w->r.x + w->r.w - (n + 1) * 24, w->r.y - TITLE_H + 1, 24, TITLE_H - 1);
}

/* Does a window without frame hide everything else? (Hidden ones are kept at the bottom.) */
static int covered(void)
{
    return nstack && (stack[nstack - 1]->flags & WIN_FULLSCREEN) && !stack[nstack - 1]->hidden;
}

struct win *hit_test(int x, int y, int *what)
{
    int i;
    *what = HIT_NONE;
    if (rect_has(menu_rect(), x, y)) {
        *what = HIT_MENU;
        return NULL;
    }
    if (rect_has(panel_rect(), x, y) && !covered()) {
        *what = HIT_PANEL;
        return NULL;
    }
    for (i = nstack - 1; i >= 0; i--) {
        struct win *w = stack[i];
        struct rect o = outer(w), big;
        int fixed = w->flags & (WIN_FIXED | WIN_FULLSCREEN), edge = 0;
        if (w->hidden) continue;
        if (w->flags & WIN_FULLSCREEN) {
            *what = HIT_CONTENT;
            return w;
        }
        big = rect_make(o.x - GRIP, o.y - GRIP, o.w + 2 * GRIP, o.h + 2 * GRIP);
        if (!rect_has(fixed || w->maximized ? o : big, x, y)) continue;
        if (rect_has(w->r, x, y)) {
            *what = HIT_CONTENT;
            return w;
        }
        if (!fixed && !w->maximized) {
            if (x <= o.x + 1) edge |= 1;
            if (x >= o.x + o.w - 2) edge |= 2;
            if (y <= o.y + 1) edge |= 4;
            if (y >= o.y + o.h - 2) edge |= 8;
            if (edge) {
                *what = HIT_EDGE + edge;
                return w;
            }
        }
        *what = rect_has(button_rect(w, 0), x, y) ? HIT_CLOSE :
                !fixed && rect_has(button_rect(w, 1), x, y) ? HIT_MAX :
                rect_has(button_rect(w, fixed ? 1 : 2), x, y) ? HIT_MIN : HIT_TITLE;
        return w;
    }
    return NULL;
}

/* ---- painting: each function paints within screen.clip ---- */

static void draw_buttons(struct win *w)
{
    int fixed = w->flags & WIN_FIXED;
    struct rect b = button_rect(w, 0);
    int x = b.x + 8, y = b.y + 7, i;

    for (i = 0; i < 2; i++) {
        gfx_line(&screen, x + i, y, x + i + 8, y + 8, 0xffffff);
        gfx_line(&screen, x + i + 8, y, x + i, y + 8, 0xffffff);
    }
    if (!fixed) {
        b = button_rect(w, 1);
        gfx_frame(&screen, rect_make(b.x + 7, b.y + 7, 10, 9), 0xffffff);
        gfx_fill(&screen, rect_make(b.x + 7, b.y + 7, 10, 2), 0xffffff);
    }
    b = button_rect(w, fixed ? 1 : 2);
    gfx_fill(&screen, rect_make(b.x + 7, b.y + 14, 10, 2), 0xffffff);
}

static void draw_window(struct win *w)
{
    struct rect o = outer(w), all = screen.clip, c;
    struct surf s;
    int on = w == focused;
    color title = on ? TITLE_ON : TITLE_OFF, edge = on ? EDGE_ON : EDGE_OFF;

    if (w->flags & WIN_FULLSCREEN) {
        w->r = rect_make((screen.w - w->bw) / 2, (screen.h - w->bh) / 2, w->bw, w->bh);
        c = rect_and(all, w->r);
        if (rect_empty(c) || area(c) != area(all)) gfx_fill(&screen, all, 0);
    } else {
        struct rect bar = rect_make(o.x + 1, o.y + 1, o.w - 2, TITLE_H - 1);
        gfx_frame(&screen, o, edge);
        if (!rect_empty(rect_and(all, bar))) {
            struct rect old;
            gfx_fill(&screen, bar, title);
            draw_buttons(w);
            old = surf_clip(&screen, rect_make(bar.x, bar.y, bar.w - 74, bar.h));
            gfx_text_on(&screen, font_get(on ? F_SMALL_BOLD : F_SMALL), bar.x + 8, bar.y + 5, w->title, -1,
                        on ? 0xffffff : 0xd8dde2, title);
            screen.clip = old;
        }
    }
    c = rect_and(all, w->r);
    if (rect_empty(c)) return;
    screen.clip = c;
    surf_init(&s, w->buf, w->bw, w->bh, w->bw);
    gfx_blit(&screen, w->r.x, w->r.y, &s, rect_make(0, 0, w->bw, w->bh));
    if (w->bw < w->r.w) gfx_fill(&screen, rect_make(w->r.x + w->bw, w->r.y, w->r.w - w->bw, w->r.h), 0xf4f4f2);
    if (w->bh < w->r.h) gfx_fill(&screen, rect_make(w->r.x, w->r.y + w->bh, w->r.w, w->r.h - w->bh), 0xf4f4f2);
    screen.clip = all;
}

static void paint(struct rect r, int level);

/* Paint r apart from its part c, at the levels below. */
static void paint_around(struct rect r, struct rect c, int level)
{
    if (c.y > r.y) paint(rect_make(r.x, r.y, r.w, c.y - r.y), level);
    if (c.y + c.h < r.y + r.h) paint(rect_make(r.x, c.y + c.h, r.w, r.y + r.h - c.y - c.h), level);
    if (c.x > r.x) paint(rect_make(r.x, c.y, c.x - r.x, c.h), level);
    if (c.x + c.w < r.x + r.w) paint(rect_make(c.x + c.w, c.y, r.x + r.w - c.x - c.w, c.h), level);
}

/* Levels: nstack + 1 the menu, nstack the panel, then windows from the top, -1 the wallpaper.
 * A full-screen window on top covers the panel. */
static void paint(struct rect r, int level)
{
    for (; level >= 0; level--) {
        struct rect c;
        if (level == nstack + 1) c = menu_rect();
        else if (level == nstack) {
            if (covered()) continue;
            c = panel_rect();
        } else if (stack[level]->hidden) continue;
        else c = outer(stack[level]);
        c = rect_and(c, r);
        if (rect_empty(c)) continue;
        screen.clip = c;
        if (level == nstack + 1) menu_draw(&screen);
        else if (level == nstack) panel_draw(&screen);
        else draw_window(stack[level]);
        paint_around(r, c, level - 1);
        return;
    }
    screen.clip = r;
    gfx_blit(&screen, 0, 0, &wallpaper, rect_make(0, 0, wallpaper.w, wallpaper.h));
}

void compose(void)
{
    struct rect all = rect_make(0, 0, screen.w, screen.h), p = pointer_rect();
    unsigned long long t0 = now_us();
    int i, n = ndmg;

    ndmg = 0;
    for (i = 0; i < n; i++) {
        struct rect hit = rect_and(dmg[i], p);
        paint(dmg[i], nstack + 1);
        stats.pixels += (unsigned)area(dmg[i]);
        if (!rect_empty(hit)) {
            screen.clip = hit;
            pointer_draw();
        }
    }
    screen.clip = all;
    dev_present();
    stats.last_us = (unsigned)(now_us() - t0);
    stats.total_us += stats.last_us;
    if (stats.last_us > stats.max_us) stats.max_us = stats.last_us;
    stats.frames++;
}
