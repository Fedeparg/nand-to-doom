/* About this computer: the smallest program with a window. */
#include "../lib/ui.h"

#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>

static struct label *up;

static void tick(void *data)
{
    char b[80];
    unsigned s = ui_ms() / 1000;
    (void)data;
    snprintf(b, sizeof b, "Running for %u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
    label_set(up, b);
    ui_timer(1000, tick, NULL);
}

static void done(void *arg)
{
    (void)arg;
    ui_quit(0);
}

static struct label *line(struct window *w, int y, int font, const char *text)
{
    struct label *l = ui_label(w, text);
    l->font = font_get(font);
    l->w.r = rect_make(24, y, w->w - 48, 28);
    return l;
}

int main(void)
{
    struct window *w = ui_window("About this computer", 420, 250, WIN_FIXED);
    struct utsname u;
    char b[200];

    memset(&u, 0, sizeof u);
    uname(&u);
    line(w, 16, F_H1, "N2D");
    line(w, 58, F_TEXT, "A computer from NAND gates up: processor, system,");
    line(w, 80, F_TEXT, "compiler, fonts and windows are all its own.");
    snprintf(b, sizeof b, "%.40s %.40s, %.40s", u.sysname, u.release, u.machine);
    line(w, 116, F_BOLD, b);
    up = line(w, 142, F_TEXT, "");
    tick(NULL);
    ui_button(w, "Close", done, NULL)->w.r = rect_make(310, 200, 86, 28);
    return ui_run();
}
