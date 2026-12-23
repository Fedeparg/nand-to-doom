/* viewer FILE: shows a picture, as large as the window; the arrow keys go through its directory. */
#include "../lib/ui.h"
#include "../web/image.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct window *win;
static struct widget view;
static struct image im;
static char dir[600], name[256], problem[200];

static int is_picture(const char *s)
{
    size_t n = strlen(s);
    return n > 4 && (!strcmp(s + n - 4, ".png") || !strcmp(s + n - 4, ".bmp") || !strcmp(s + n - 4, ".gif"));
}

static void load(void)
{
    char path[900];
    unsigned char *data = NULL;
    long size = 0;
    size_t n;
    FILE *f;

    free(im.px);
    im.px = NULL;
    *problem = 0;
    snprintf(path, sizeof path, "%s%s", dir, name);
    f = fopen(path, "rb");
    if (!f) {
        snprintf(problem, sizeof problem, "%.80s: %s", name, strerror(errno));
    } else {
        do {
            unsigned char *p = realloc(data, (size_t)size + 65536);
            if (!p) break;
            data = p;
            n = fread(data + size, 1, 65536, f);
            size += (long)n;
        } while (n && size < 64l << 20);
        fclose(f);
        if (image_decode(data, size, UI_BG, &im) < 0) snprintf(problem, sizeof problem, "%.80s is damaged, or no picture that I know", name);
        free(data);
    }
    snprintf(path, sizeof path, "%.70s - Viewer", name);
    ui_title(win, path);
    widget_dirty(&view);
}

static void step(int by)                /* the next name of a picture after this one, or the first */
{
    DIR *d = opendir(*dir ? dir : ".");
    struct dirent *e;
    char best[256] = "", end[256] = "";
    if (!d) return;
    while ((e = readdir(d)) != NULL) {
        const char *s = e->d_name;
        if (!is_picture(s) || strlen(s) > 255) continue;
        if (strcmp(s, name) * by > 0 && (!*best || strcmp(s, best) * by < 0)) strcpy(best, s);
        if (!*end || strcmp(s, end) * by < 0) strcpy(end, s);
    }
    closedir(d);
    if (!*best) strcpy(best, end);
    if (!*best) return;
    strcpy(name, best);
    load();
}

static void draw(struct widget *w, struct surf *s)
{
    struct surf from;
    int iw = im.w, ih = im.h;
    gfx_fill(s, w->r, UI_BG);
    if (!im.px) {
        const struct font *f = font_get(F_TEXT);
        gfx_text(s, f, (w->r.w - font_width(f, problem, -1)) / 2, w->r.h / 2 - 8, problem, -1, UI_DIM);
        return;
    }
    surf_init(&from, im.px, iw, ih, iw);
    if (iw > w->r.w || ih > w->r.h) {   /* only ever smaller */
        if ((long long)iw * w->r.h > (long long)ih * w->r.w) ih = (int)((long long)ih * w->r.w / iw), iw = w->r.w;
        else iw = (int)((long long)iw * w->r.h / ih), ih = w->r.h;
    }
    if (iw < 1) iw = 1;
    if (ih < 1) ih = 1;
    if (iw == im.w && ih == im.h) gfx_blit(s, (w->r.w - iw) / 2, (w->r.h - ih) / 2, &from, rect_make(0, 0, iw, ih));
    else gfx_scale(s, rect_make((w->r.w - iw) / 2, (w->r.h - ih) / 2, iw, ih), &from);
}

static int key(struct widget *w, const struct key *k)
{
    (void)w;
    if (k->usage == K_RIGHT || k->usage == K_PGDN || k->ch == ' ') step(1);
    else if (k->usage == K_LEFT || k->usage == K_PGUP) step(-1);
    else if (k->usage == K_ESC || k->ch == 'q') ui_quit(0);
    else return 0;
    return 1;
}

static void describe(struct widget *w, struct text *t)
{
    text_printf(t, "  picture \"%s\" %d %d %d %d\n  status \"%s %dx%d\" 0 0 0 0\n", name, w->r.x, w->r.y, w->r.w, w->r.h, problem, im.w, im.h);
}

static void layout(struct window *w) { view.r = rect_make(0, 0, w->w, w->h); }

int main(int argc, char **argv)
{
    const char *slash;
    int w = 480, h = 360;
    if (argc != 2) {
        fprintf(stderr, "usage: viewer FILE\n");
        return 2;
    }
    slash = strrchr(argv[1], '/');
    snprintf(dir, sizeof dir, "%.*s", slash ? (int)(slash - argv[1]) + 1 : 0, argv[1]);
    snprintf(name, sizeof name, "%s", slash ? slash + 1 : argv[1]);
    win = ui_window("Viewer", w, h, 0);
    view.draw = draw;
    view.key = key;
    view.describe = describe;
    view.focusable = 1;
    widget_add(win, &view);
    widget_focus(&view);
    win->layout = layout;
    ui_layout(win);
    load();
    return ui_run();
}
