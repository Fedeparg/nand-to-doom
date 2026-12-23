/* The panel at the bottom, the menu, the wallpaper and the settings file. */
#include "wm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define PANEL_BG RGB(0x1f, 0x26, 0x2e)
#define PANEL_FG RGB(0xe6, 0xe9, 0xec)
#define PANEL_LIT RGB(0x3a, 0x47, 0x55)
#define ACCENT RGB(0xd9, 0x6a, 0x29)
#define MENU_BG RGB(0xf4, 0xf4, 0xf2)
#define MENU_FG RGB(0x22, 0x26, 0x2a)

#define MENU_BUTTON_W 64
#define ITEM_H 26
#define MENU_W 210
#define MAX_ITEMS 24

struct settings settings = { 1024, 768, LAYOUT_US, 0 };
struct surf wallpaper;

static struct item { char name[40], command[120]; } items[MAX_ITEMS];
static int nitems;
static char autorun[4][120];
static int nautorun;
static int is_open, hot = -1;
static char clock_text[16];

/* ---- settings: one "word values..." per line, # comments ---- */

static void copy(char *d, const char *s, size_t size)
{
    strncpy(d, s, size - 1);
    d[size - 1] = 0;
}

static int in_path(const char *program)
{
    static const char *const dirs[] = { "/bin", "/usr/bin" };
    char path[160];
    size_t i, n = strcspn(program, " ");

    if (program[0] == '/') {
        snprintf(path, sizeof path, "%.*s", (int)n, program);
        return access(path, X_OK) == 0;
    }
    for (i = 0; i < 2; i++) {
        const char *dir = getenv("N2D_BIN") ? getenv("N2D_BIN") : dirs[i];
        snprintf(path, sizeof path, "%s/%.*s", dir, (int)n, program);
        if (access(path, X_OK) == 0) return 1;
    }
    return 0;
}

/* "menu NAME = COMMAND", left out if the program is not installed */
static void add_item(char *p)
{
    char *eq = strstr(p, " = "), *program;
    if (!eq || nitems == MAX_ITEMS) return;
    *eq = 0;
    program = eq + 3;
    if (!strncmp(program, "takeover ", 9)) program += 9;
    if (!in_path(program)) return;
    copy(items[nitems].name, p, sizeof items->name);
    copy(items[nitems].command, eq + 3, sizeof items->command);
    nitems++;
}

void settings_read(const char *file)
{
    static char line[256];
    FILE *f = fopen(file, "r");

    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char *p = line, *arg;
        int n;
        line[strcspn(line, "\r\n")] = 0;
        n = (int)strcspn(p, " ");
        arg = p[n] ? p + n + 1 : p + n;
        p[n] = 0;
        if (!strcmp(p, "size")) sscanf(arg, "%d %d", &settings.width, &settings.height);
        else if (!strcmp(p, "timezone")) settings.zone = atoi(arg);
        else if (!strcmp(p, "menu")) add_item(arg);
        else if (!strcmp(p, "layout") && keymap_layout(arg) >= 0) settings.layout = keymap_layout(arg);
        else if (!strcmp(p, "autostart") && nautorun < 4) copy(autorun[nautorun++], arg, sizeof *autorun);
    }
    fclose(f);
}

void autostart(void)
{
    int i;
    for (i = 0; i < nautorun; i++) spawn(autorun[i]);
}

/* ---- wallpaper: traces of a circuit board on a gradient ---- */

static unsigned seed = 20261224;
static int rnd(int n)
{
    seed = seed * 1103515245u + 12345u;
    return (int)((seed >> 16) % (unsigned)n);
}

static void via(int x, int y, color c, color hole)
{
    gfx_fill(&wallpaper, rect_make(x - 2, y - 3, 5, 7), c);
    gfx_fill(&wallpaper, rect_make(x - 3, y - 2, 7, 5), c);
    gfx_fill(&wallpaper, rect_make(x - 1, y - 1, 3, 3), hole);
}

static void trace(int x, int y, color c, color hole)
{
    int i, dx = rnd(2) ? 1 : -1, dy = rnd(2) ? 1 : -1;
    via(x, y, c, hole);
    for (i = 0; i < 3; i++) {
        int straight = 30 + rnd(140), slant = 10 + rnd(60), nx = x + dx * straight, k;
        gfx_fill(&wallpaper, rect_make(dx > 0 ? x : nx, y, straight + 1, 2), c);
        x = nx;
        for (k = 0; k < 2; k++) gfx_line(&wallpaper, x, y + k, x + dx * slant, y + dy * slant + k, c);
        x += dx * slant;
        y += dy * slant;
    }
    via(x, y, c, hole);
}

/* The NAND symbol, drawn with squares along its outline */
static void nand(int x, int y, int u, color c)
{
    int i, t = u / 6;
    struct surf *s = &wallpaper;
    gfx_fill(s, rect_make(x, y, t, 4 * u), c);
    gfx_fill(s, rect_make(x, y, 2 * u, t), c);
    gfx_fill(s, rect_make(x, y + 4 * u - t, 2 * u, t), c);
    for (i = -2 * u; i <= 2 * u; i++) {     /* half circle of radius 2u around (x + 2u, y + 2u) */
        int o = 0, in = 0, r = 2 * u, q = r - t;
        while ((o + 1) * (o + 1) + i * i <= r * r) o++;
        if (i * i < q * q) while ((in + 1) * (in + 1) + i * i <= q * q) in++;
        gfx_fill(s, rect_make(x + 2 * u + in, y + 2 * u + i, o - in + 1, 1), c);
    }
    for (i = -u / 2; i <= u / 2; i++) {     /* the bubble */
        int o = 0, in = 0, r = u / 2, q = r - t;
        while ((o + 1) * (o + 1) + i * i <= r * r) o++;
        if (i * i < q * q) while ((in + 1) * (in + 1) + i * i <= q * q) in++;
        gfx_fill(s, rect_make(x + 4 * u + r - o, y + 2 * u + i, o - in + 1, 1), c);
        gfx_fill(s, rect_make(x + 4 * u + r + in, y + 2 * u + i, o - in + 1, 1), c);
    }
    gfx_fill(s, rect_make(x - u, y + u, u, t), c);
    gfx_fill(s, rect_make(x - u, y + 3 * u - t, u, t), c);
    gfx_fill(s, rect_make(x + 5 * u, y + 2 * u - t / 2, u, t), c);
}

void wallpaper_make(int w, int h)
{
    const color top = RGB(0x1b, 0x3b, 0x5a), bottom = RGB(0x2a, 0x7a, 0x78);
    color *px = malloc((size_t)w * (size_t)h * sizeof *px);
    const struct font *f = font_get(F_H1);
    int y, i, u = h / 32;

    if (!px) {
        fprintf(stderr, "desktop: no memory for the wallpaper\n");
        exit(1);
    }
    surf_init(&wallpaper, px, w, h, w);
    for (y = 0; y < h; y++) gfx_fill(&wallpaper, rect_make(0, y, w, 1), gfx_mix(top, bottom, y * 256 / h));
    for (i = 0; i < 26; i++) {
        int ty = rnd(h);
        color ground = gfx_mix(top, bottom, ty * 256 / h);
        trace(rnd(w), ty, gfx_mix(ground, 0xffffff, 14), ground);
    }
    nand(w / 2 - 3 * u, h / 2 - 5 * u, u, gfx_mix(top, 0xffffff, 130));
    gfx_text(&wallpaper, f, (w - font_width(f, "N2D", -1)) / 2, h / 2 + u, "N2D", -1, gfx_mix(top, 0xffffff, 170));
}

/* ---- panel ---- */

struct rect panel_rect(void) { return rect_make(0, screen.h - PANEL_H, screen.w, PANEL_H); }

static struct rect menu_button(void) { return rect_make(0, screen.h - PANEL_H, MENU_BUTTON_W, PANEL_H); }
static struct rect clock_rect(void) { return rect_make(screen.w - 62, screen.h - PANEL_H, 62, PANEL_H); }
static struct rect layout_rect(void) { return rect_make(screen.w - 98, screen.h - PANEL_H, 36, PANEL_H); }

/* The windows in order of creation */
static int by_age(struct win **out)
{
    int i, k;
    for (i = 0; i < nstack; i++) {
        for (k = i; k > 0 && out[k - 1]->serial > stack[i]->serial; k--) out[k] = out[k - 1];
        out[k] = stack[i];
    }
    return nstack;
}

static struct rect task_rect(int i, int n)
{
    int room = screen.w - MENU_BUTTON_W - 98 - 12, each = n ? room / n : room;
    if (each > 170) each = 170;
    return rect_make(MENU_BUTTON_W + 6 + i * each, screen.h - PANEL_H + 3, each - 4, PANEL_H - 6);
}

static void centred(struct surf *s, const struct font *f, struct rect r, const char *t, color fg)
{
    gfx_text(s, f, r.x + (r.w - font_width(f, t, -1)) / 2, r.y + (r.h - f->height) / 2, t, -1, fg);
}

void panel_draw(struct surf *s)
{
    struct win *w[MAX_WINDOWS];
    int i, n = by_age(w);
    const struct font *f = font_get(F_SMALL);
    char name[3];

    gfx_fill(s, panel_rect(), PANEL_BG);
    gfx_fill(s, menu_button(), is_open ? PANEL_LIT : ACCENT);
    centred(s, font_get(F_BOLD), menu_button(), "N2D", 0xffffff);
    for (i = 0; i < n; i++) {
        struct rect r = task_rect(i, n), old;
        gfx_fill(s, r, w[i] == focused ? PANEL_LIT : PANEL_BG);
        if (w[i] == focused) gfx_fill(s, rect_make(r.x, r.y + r.h - 2, r.w, 2), ACCENT);
        old = surf_clip(s, rect_make(r.x + 6, r.y, r.w - 12, r.h));
        gfx_text(s, f, r.x + 8, r.y + (r.h - f->height) / 2, w[i]->title, -1, w[i]->hidden ? 0x8a939c : PANEL_FG);
        s->clip = old;
    }
    name[0] = (char)(keymap_name(keymap.layout)[0] - 32);
    name[1] = (char)(keymap_name(keymap.layout)[1] - 32);
    name[2] = 0;
    centred(s, f, layout_rect(), name, 0xa9b4be);
    centred(s, f, clock_rect(), clock_text, PANEL_FG);
}

void panel_changed(void) { damage(panel_rect()); }

int panel_tick(void)
{
    time_t now = time(NULL) + settings.zone * 60;
    struct tm *t = gmtime(&now);
    char text[16];

    snprintf(text, sizeof text, "%02d:%02d", t->tm_hour, t->tm_min);
    if (strcmp(text, clock_text)) {
        strcpy(clock_text, text);
        damage(clock_rect());
    }
    return (60 - t->tm_sec) * 1000;
}

void panel_click(int x, int y)
{
    struct win *w[MAX_WINDOWS];
    int i, n = by_age(w);

    if (rect_has(menu_button(), x, y)) {
        menu_open(!is_open);
        return;
    }
    menu_open(0);
    if (rect_has(layout_rect(), x, y)) {
        keymap.layout = (keymap.layout + 1) % LAYOUT_COUNT;
        keymap.dead = 0;
        damage(layout_rect());
        return;
    }
    for (i = 0; i < n; i++)
        if (rect_has(task_rect(i, n), x, y)) {
            if (w[i] == focused) {
                win_hide(w[i], 1);
            } else {
                win_hide(w[i], 0);
                win_raise(w[i]);
                focus_win(w[i]);
            }
            return;
        }
}

/* ---- menu: the items of the settings, then "Quit" ---- */

struct rect menu_rect(void)
{
    int h = (nitems + 1) * ITEM_H + 9;
    return is_open ? rect_make(0, screen.h - PANEL_H - h, MENU_W, h) : rect_make(0, 0, 0, 0);
}

static struct rect item_rect(int i)
{
    struct rect m = menu_rect();
    return rect_make(m.x + 1, m.y + 1 + i * ITEM_H + (i == nitems ? 7 : 0), m.w - 2, ITEM_H);
}

void menu_open(int on)
{
    if (on == is_open) return;
    damage(menu_rect());
    is_open = on;
    hot = -1;
    damage(menu_rect());
    damage(menu_button());
}

int menu_is_open(void) { return is_open; }

void menu_draw(struct surf *s)
{
    const struct font *f = font_get(F_TEXT);
    struct rect m = menu_rect();
    int i;

    gfx_fill(s, m, MENU_BG);
    gfx_frame(s, m, PANEL_BG);
    for (i = 0; i <= nitems; i++) {
        struct rect r = item_rect(i);
        if (i == hot) gfx_fill(s, r, ACCENT);
        gfx_text(s, f, r.x + 14, r.y + (ITEM_H - f->height) / 2, i < nitems ? items[i].name : "Close the desktop", -1,
                 i == hot ? 0xffffff : MENU_FG);
    }
    gfx_fill(s, rect_make(m.x + 8, item_rect(nitems).y - 4, m.w - 16, 1), 0xc4c8cc);
}

static void set_hot(int i)
{
    if (i == hot) return;
    if (hot >= 0) damage(item_rect(hot));
    hot = i;
    if (hot >= 0) damage(item_rect(hot));
}

static int item_at(int x, int y)
{
    int i;
    for (i = 0; i <= nitems; i++)
        if (rect_has(item_rect(i), x, y)) return i;
    return -1;
}

static void choose(int i)
{
    menu_open(0);
    if (i < 0) return;
    if (i < nitems) spawn(items[i].command);
    else spawn(NULL);
}

void menu_hover(int x, int y) { set_hot(item_at(x, y)); }
void menu_click(int x, int y) { choose(item_at(x, y)); }

int menu_key(int usage)
{
    if (!is_open) return 0;
    if (usage == K_ESC) menu_open(0);
    else if (usage == K_DOWN) set_hot(hot >= nitems ? 0 : hot + 1);
    else if (usage == K_UP) set_hot(hot <= 0 ? nitems : hot - 1);
    else if (usage == K_ENTER) choose(hot);
    return 1;
}

int panel_describe(char *out, int size)
{
    struct win *w[MAX_WINDOWS];
    int i, n = by_age(w), at;
    struct rect r = menu_button();

    at = snprintf(out, (size_t)size, "panel layout %s\n  button \"N2D\" %d %d %d %d\n", keymap_name(keymap.layout), r.x,
                  r.y, r.w, r.h);
    for (i = 0; i < n && at < size - 200; i++) {
        r = task_rect(i, n);
        at += snprintf(out + at, (size_t)(size - at), "  task \"%s\" %d %d %d %d\n", w[i]->title, r.x, r.y, r.w, r.h);
    }
    if (is_open)
        for (i = 0; i <= nitems && at < size - 200; i++) {
            r = item_rect(i);
            at += snprintf(out + at, (size_t)(size - at), "  menu \"%s\" %d %d %d %d%s\n",
                           i < nitems ? items[i].name : "Close the desktop", r.x, r.y, r.w, r.h, i == hot ? " hot" : "");
        }
    return at;
}
