/* browser [ADDRESS]: a simple web browser. */
#include "../lib/ui.h"
#include "../web/fetch.h"
#include "../web/layout.h"

#include <ctype.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BAR_H 34
#define STATUS_H 20
#define HISTORY 50
#define HOME "file:/usr/share/desktop/start.html"
#define PATIENCE_MS 30000
#define MAX_LOADS 4                     /* pictures and style sheets at the same time */
#define MAX_SHEETS 32                   /* of a page; the others are ignored */
#define MAX_PICTURES 256
#define MAX_PIXELS (8 << 20)            /* of all pictures together: 32 MiB */

static struct window *win;
static struct widget page, status;
static struct scrollbar *bar;
static struct field *address;
static struct button *back_button, *forward_button, *reload_button;

static struct { char *url; int y; } history[HISTORY];
static int nhistory, here = -1;         /* where we are in it */

static struct {
    char url[URL_MAX];
    struct document *doc;
    struct sheet *sheet;
    struct layout *layout;
    struct picture *pictures;
    struct node *focus;                 /* the form field that takes the keys */
    int x;                              /* scrolled to the right */
    int wanted_y;                       /* once the page is high enough; -1 */
    int unstyled;                       /* a style sheet has arrived since the last restyle */
    int npictures, pixels;
} now;

static struct fetch *loading;           /* the next page */
static int going;                       /* where in the history it will be: here + 1, or an earlier or later place */
static int going_y;
static struct load { struct fetch *f; struct picture *pic; struct node *link; } loads[MAX_LOADS];
static char message[400];
static const struct item *hovered;

static void next_load(void);
static void restyle(void);
static void too_long(void *data);

/* ---- showing ---- */

static void say(const char *s)
{
    if (!strcmp(message, s)) return;
    snprintf(message, sizeof message, "%s", s);
    widget_dirty(&status);
}

static void update_buttons(void)
{
    button_enable(back_button, here > 0);
    button_enable(forward_button, here < nhistory - 1);
}

static void scroll_to(int y)
{
    scrollbar_set(bar, now.layout ? now.layout->h : 0, page.r.h, y);
    widget_dirty(&page);
}

static void lay_out(void)
{
    int y = bar->pos;
    if (!now.doc) return;
    if (now.unstyled) restyle();
    layout_free(now.layout);
    hovered = NULL;
    now.layout = layout_page(now.doc, page.r.w);
    if (now.wanted_y >= 0 && now.layout->h - page.r.h >= now.wanted_y) {
        y = now.wanted_y;
        now.wanted_y = -1;
    }
    scroll_to(y);
}

static void later_layout(void *data)
{
    (void)data;
    lay_out();
}

static void draw(struct widget *w, struct surf *s)
{
    if (now.layout) layout_draw(now.layout, s, w->r.x - now.x, w->r.y - bar->pos, win->focus == w ? now.focus : NULL);
    else gfx_fill(s, w->r, UI_PAPER);
}

static void draw_status(struct widget *w, struct surf *s)
{
    const struct font *f = font_get(F_SMALL);
    gfx_fill(s, w->r, UI_BG);
    gfx_fill(s, rect_make(w->r.x, w->r.y, w->r.w, 1), UI_LINE);
    gfx_text(s, f, w->r.x + 8, w->r.y + 3, message, -1, UI_DIM);
}

/* ---- the page that is shown ---- */

static void drop_page(void)
{
    struct picture *p, *next;
    int i;
    for (i = 0; i < MAX_LOADS; i++)
        if (loads[i].f) {
            if (loads[i].f->fd >= 0) ui_watch(loads[i].f->fd, 0, NULL, NULL);
            fetch_free(loads[i].f);
            loads[i].f = NULL;
        }
    ui_timer(-1, later_layout, NULL);
    for (p = now.pictures; p; p = next) {
        next = p->next;
        free(p->im.px);
        free(p->url);
        free(p);
    }
    hovered = NULL;
    layout_free(now.layout);
    css_free(now.sheet);
    if (now.doc) layout_controls_free(now.doc);
    html_free(now.doc);
    memset(&now, 0, sizeof now);
    now.wanted_y = -1;
}

static struct picture *picture(const char *url)
{
    struct picture *p;
    for (p = now.pictures; p; p = p->next)
        if (!strcmp(p->url, url)) return p;
    p = calloc(1, sizeof *p);
    if (!p || !(p->url = malloc(strlen(url) + 1))) exit(1);
    strcpy(p->url, url);
    p->next = now.pictures;
    now.pictures = p;
    now.npictures++;
    return p;
}

static int is_sheet(const struct node *n)
{
    const char *rel = node_attr(n, "rel"), *media = node_attr(n, "media");
    return n->tag == TAG_link && rel && strstr(rel, "stylesheet") && !strstr(rel, "alternate") && node_attr(n, "href") &&
           !(media && strstr(media, "print"));
}

/* All style sheets, in their order; loaded ones are kept in extra. */
static void restyle(void)
{
    struct node *n;
    now.unstyled = 0;
    css_free(now.sheet);
    now.sheet = css_new(page.r.w);
    if (!now.sheet) exit(1);
    for (n = now.doc->html; n; n = node_after(n, now.doc->html)) {
        if (n->tag == TAG_style && n->first) css_add(now.sheet, n->first->text, n->first->len);
        else if (is_sheet(n) && n->extra) css_add(now.sheet, n->extra, (int)strlen(n->extra));
    }
    css_apply(now.sheet, now.doc);
}

static const char *base_url(void)
{
    struct node *b = node_find(now.doc->head, TAG_base);
    const char *href = b ? node_attr(b, "href") : NULL;
    static char out[URL_MAX];
    return href && url_resolve(now.url, href, out) == 0 ? out : now.url;
}

static void show_html(const char *url, const char *s, int len, const char *charset)
{
    struct node *n;
    struct text title = { NULL, 0, 0 };
    char full[URL_MAX], base[URL_MAX];
    int sheets = 0;

    drop_page();
    snprintf(now.url, sizeof now.url, "%s", url);
    now.doc = html_parse(s, len, charset);
    if (!now.doc) exit(1);
    layout_controls(now.doc);
    strcpy(base, base_url());
    for (n = now.doc->html; n; n = node_after(n, now.doc->html)) {
        const char *src = n->tag == TAG_img && now.npictures < MAX_PICTURES ? node_attr(n, "src") : NULL;
        if (src && url_resolve(base, src, full) == 0) n->extra = picture(full);
        if (is_sheet(n) && ++sheets > MAX_SHEETS) n->extra = (void *)"";
    }
    n = node_find(now.doc->html, TAG_title);
    if (n) {
        const char *t;
        node_text(n, &title);
        for (t = title.s ? title.s : ""; isspace((unsigned char)*t); t++) {}
        snprintf(full, sizeof full, "%.80s - Browser", t);
        text_free(&title);
    } else {
        snprintf(full, sizeof full, "%.80s - Browser", url);
    }
    for (len = 0; full[len]; len++) if ((unsigned char)full[len] < ' ') full[len] = ' ';
    ui_title(win, full);
    restyle();
    scrollbar_set(bar, 0, page.r.h, 0);
}

static void add_escaped(struct text *t, const char *s, int len)
{
    int i, from = 0;
    for (i = 0; i <= len; i++)
        if (i == len || s[i] == '<' || s[i] == '&') {
            text_add(t, s + from, i - from);
            if (i < len) text_add(t, s[i] == '<' ? "&lt;" : "&amp;", -1);
            from = i + 1;
        }
}

static void show_error(const char *url, const char *why)
{
    struct text t = { NULL, 0, 0 };
    text_add(&t, "<title>Problem</title><body style='margin:40px'><h2>The page cannot be shown</h2><p>", -1);
    add_escaped(&t, why, (int)strlen(why));
    text_add(&t, "<p style='color:#70787f'>", -1);
    add_escaped(&t, url, (int)strlen(url));
    show_html(url, t.s, t.len, "utf-8");
    text_free(&t);
}

static void loaded(void)                /* the next page has arrived */
{
    struct fetch *f = loading;
    const char *hash = strchr(f->url, '#');

    loading = NULL;
    ui_timer(-1, too_long, NULL);
    if (here >= 0 && here < nhistory) history[here].y = bar->pos;
    if (going >= HISTORY) {
        free(history[0].url);
        memmove(history, history + 1, (HISTORY - 1) * sizeof *history);
        nhistory--;
        going--;
        here--;
    }
    if (going_y < 0) {                  /* a new place: what was ahead is forgotten */
        while (nhistory > going) free(history[--nhistory].url);
        nhistory++;
        history[going].url = NULL;
    }
    here = going;
    free(history[here].url);
    history[here].url = malloc(strlen(f->url) + 1);
    if (!history[here].url) exit(1);
    strcpy(history[here].url, f->url);
    update_buttons();
    if (*f->error) {
        show_error(f->url, f->error);
    } else if (!strncmp(f->type, "image/", 6)) {
        struct text t = { NULL, 0, 0 };
        struct picture *p;
        text_add(&t, "<title>Picture</title><img src=\"", -1);
        add_escaped(&t, f->url, (int)strlen(f->url));
        text_add(&t, "\">", -1);
        show_html(f->url, t.s, t.len, "utf-8");
        text_free(&t);
        p = now.pictures;               /* no need to fetch it again */
        if (p) p->state = image_decode((unsigned char *)f->body, f->len, 0xffffff, &p->im) == 0 ? PIC_READY : PIC_FAILED;
        if (p && p->state == PIC_FAILED) show_error(f->url, "This picture is damaged, or of a kind that I do not know.");
    } else if (!strcmp(f->type, "text/html") || !strcmp(f->type, "application/xhtml+xml")) {
        show_html(f->url, f->body, f->len, f->charset);
    } else if (!strncmp(f->type, "text/", 5) || !strcmp(f->type, "application/json") || !strcmp(f->type, "application/javascript")) {
        struct text t = { NULL, 0, 0 };
        text_add(&t, "<pre>\n", -1);
        add_escaped(&t, f->body, f->len);
        show_html(f->url, t.s, t.len, f->charset);
        text_free(&t);
    } else {
        char why[200];
        snprintf(why, sizeof why, "I do not know how to show documents of the type %s.", f->type);
        show_error(f->url, why);
    }
    now.wanted_y = going_y;
    lay_out();
    if (hash && going_y < 0) {
        int y = layout_find(now.layout, hash + 1);
        if (y >= 0) scroll_to(y);
    }
    field_set(address, now.url);
    address->mark = address->at;
    widget_focus(&page);
    say("");
    fetch_free(f);
    next_load();
}

/* ---- loading ---- */

static void page_ready(int fd, int revents, void *data)
{
    (void)revents;
    (void)data;
    ui_watch(fd, 0, NULL, NULL);
    fetch_step(loading);
    if (loading->done) loaded();
    else {
        ui_watch(loading->fd, loading->events, page_ready, NULL);
        if (loading->n) {
            char t[100];
            snprintf(t, sizeof t, "Loading: %d KiB", loading->n / 1024);
            say(t);
        }
    }
}

static void too_long(void *data)
{
    (void)data;
    if (!loading) return;
    if (loading->fd >= 0) ui_watch(loading->fd, 0, NULL, NULL);
    fetch_fail(loading, "The answer takes too long.");
    loaded();
}

/* place: where in the history; y: scroll there, or -1 for a new page */
static void go(const char *url, int place, int y)
{
    char t[300];
    if (loading) {
        if (loading->fd >= 0) ui_watch(loading->fd, 0, NULL, NULL);
        fetch_free(loading);
    }
    going = place;
    going_y = y;
    snprintf(t, sizeof t, "Opening %.250s", url);
    say(t);
    loading = fetch_start(url);
    if (!loading) exit(1);
    if (loading->done) {
        loaded();
        return;
    }
    ui_watch(loading->fd, loading->events, page_ready, NULL);
    ui_timer(PATIENCE_MS, too_long, NULL);
}

static void visit(const char *url)
{
    const char *hash = strchr(url, '#');
    if (hash && now.layout && !strncmp(now.url, url, (size_t)(hash - url)) && (!now.url[hash - url] || now.url[hash - url] == '#')) {
        int y = layout_find(now.layout, hash + 1);      /* within the page */
        if (y >= 0) scroll_to(y);
        return;
    }
    go(url, here + 1, -1);
}

static void back(void *arg) { (void)arg; if (here > 0) go(history[here - 1].url, here - 1, history[here - 1].y); }
static void forward(void *arg) { (void)arg; if (here < nhistory - 1) go(history[here + 1].url, here + 1, history[here + 1].y); }
static void reload(void *arg) { (void)arg; if (here >= 0) go(history[here].url, here, bar->pos); }

static void entered(struct field *f)
{
    char url[URL_MAX];
    if (!*f->s) return;
    url_guess(f->s, url);
    visit(url);
}

static void load_done(struct load *l)
{
    struct fetch *f = l->f;
    int good = !*f->error && f->status < 400;
    l->f = NULL;
    if (l->pic) {
        struct image *im = &l->pic->im;
        l->pic->state = good && image_decode((unsigned char *)f->body, f->len, now.layout ? now.layout->bg : 0xffffff, im) == 0 ? PIC_READY : PIC_FAILED;
        if (l->pic->state == PIC_READY && (now.pixels += im->w * im->h) > MAX_PIXELS) {
            now.pixels -= im->w * im->h;
            free(im->px);
            im->px = NULL;
            l->pic->state = PIC_FAILED;
        }
        if (l->pic->state == PIC_READY) ui_timer(100, later_layout, NULL);     /* several together */
    } else {
        if (good) l->link->extra = arena_text(&now.doc->mem, f->body, f->len);
        else l->link->extra = (void *)"";
        now.unstyled = 1;
        ui_timer(0, later_layout, NULL);
    }
    fetch_free(f);
}

static void load_ready(int fd, int revents, void *data)
{
    struct load *l = data;
    (void)revents;
    ui_watch(fd, 0, NULL, NULL);
    fetch_step(l->f);
    if (!l->f->done) {
        ui_watch(l->f->fd, l->f->events, load_ready, l);
        return;
    }
    load_done(l);
    next_load();
}

/* Only pages that are files themselves can show other files. */
static int forbidden(const char *url)
{
    struct url u;
    return !strncmp(url, "file:", 5) && url_parse(now.url, &u) == 0 && strcmp(u.scheme, "file");
}

/* Keeps a few requests under way: style sheets first, then pictures. */
static void next_load(void)
{
    int i;
    for (i = 0; i < MAX_LOADS; i++) {
        struct load *l = &loads[i];
        struct node *n;
        struct picture *p;
        char url[URL_MAX];
        while (!l->f) {
            l->pic = NULL;
            l->link = NULL;
            for (n = now.doc->html; n; n = node_after(n, now.doc->html)) {
                int k, busy = 0;
                if (!is_sheet(n) || n->extra) continue;
                for (k = 0; k < MAX_LOADS; k++) busy |= loads[k].f && loads[k].link == n;
                if (busy) continue;
                if (url_resolve(base_url(), node_attr(n, "href"), url) == 0 && !forbidden(url)) break;
                n->extra = (void *)"";
            }
            if (n) {
                l->link = n;
            } else {
                for (p = now.pictures; p && p->state != PIC_WANTED; p = p->next) {}
                if (!p) break;
                l->pic = p;
                p->state = PIC_LOADING;
                snprintf(url, sizeof url, "%s", p->url);
                if (forbidden(url)) {
                    p->state = PIC_FAILED;
                    continue;
                }
            }
            l->f = fetch_start(url);
            if (!l->f) exit(1);
            if (l->f->done) load_done(l);
            else ui_watch(l->f->fd, l->f->events, load_ready, l);
        }
    }
}

/* ---- forms ---- */

static void add_encoded(struct text *t, const char *s)
{
    char b[4];
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (isalnum(c) || strchr("-_.*", c)) text_add(t, s, 1);
        else if (c == ' ') text_add(t, "+", 1);
        else sprintf(b, "%%%02X", c), text_add(t, b, 3);
    }
}

static void submit(struct node *by)
{
    struct control *b = by->extra;
    struct node *form = b->form, *n;
    const char *action, *method;
    struct text t = { NULL, 0, 0 };
    char url[URL_MAX];
    int count = 0;

    if (!form) return;
    method = node_attr(form, "method");
    if (method && (method[0] == 'p' || method[0] == 'P')) {
        say("This browser sends only forms of the kind GET.");
        return;
    }
    action = node_attr(form, "action");
    if (url_resolve(base_url(), action && *action ? action : now.url, url) < 0) return;
    url[strcspn(url, "?#")] = 0;
    text_add(&t, url, -1);
    for (n = form; n; n = node_after(n, form)) {
        const struct control *k = n->extra;
        const char *name = node_attr(n, "name"), *v;
        if (!name || (n->tag != TAG_input && n->tag != TAG_button && n->tag != TAG_textarea)) continue;
        if (k->kind == CTL_BUTTON && n != by) continue;
        if ((k->kind == CTL_CHECK || k->kind == CTL_RADIO) && !k->checked) continue;
        text_add(&t, count++ ? "&" : "?", 1);
        add_encoded(&t, name);
        text_add(&t, "=", 1);
        v = k->kind == CTL_CHECK || k->kind == CTL_RADIO || n->tag == TAG_button ? node_attr(n, "value") : k->value.s;
        add_encoded(&t, v ? v : k->kind == CTL_CHECK ? "on" : "");
    }
    if (t.len < URL_MAX) visit(t.s);
    text_free(&t);
}

static void use_control(struct node *n)
{
    struct control *k = n->extra;
    const char *type = node_attr(n, "type");
    now.focus = k->kind == CTL_TEXT || k->kind == CTL_PASSWORD ? n : NULL;
    if (k->kind == CTL_CHECK) {
        k->checked = !k->checked;
    } else if (k->kind == CTL_RADIO) {
        struct node *root = k->form ? k->form : now.doc->body, *o;
        const char *name = node_attr(n, "name");
        for (o = root; o; o = node_after(o, root)) {
            struct control *c = o->extra;
            const char *other = node_attr(o, "name");
            if (o->tag == TAG_input && c->kind == CTL_RADIO && other && name && !strcmp(other, name)) c->checked = 0;
        }
        k->checked = 1;
    } else if (k->kind == CTL_BUTTON && !(type && (!strcmp(type, "button") || !strcmp(type, "reset")))) {
        submit(n);
        return;
    }
    widget_dirty(&page);
}

/* ---- input ---- */

static const struct item *item_under(const struct mouse *m)
{
    if (!now.layout || m->x < 0 || m->y < 0 || m->x >= page.r.w || m->y >= page.r.h) return NULL;
    return layout_at(now.layout, m->x + now.x, m->y + bar->pos);
}

static void mouse(struct widget *w, const struct mouse *m)
{
    static const struct item *pressed;
    const struct item *it = item_under(m);
    char url[URL_MAX];
    (void)w;

    switch (m->kind) {
    case M_WHEEL: scroll_to(bar->pos - 60 * m->wheel); return;
    case M_MOVE: case M_LEAVE:
        if (m->kind == M_LEAVE) it = NULL;
        if (it == hovered) return;
        hovered = it;
        if (loading) return;
        if (it && it->link && url_resolve(base_url(), node_attr(it->link, "href"), url) == 0) say(url);
        else say("");
        return;
    case M_DOWN:
        pressed = m->button == 0 ? it : NULL;
        if (now.focus && !(it && it->kind == I_CONTROL)) now.focus = NULL, widget_dirty(&page);
        return;
    case M_UP:
        if (!it || it != pressed) return;
        pressed = NULL;
        if (it->kind == I_CONTROL) use_control(it->node);
        else if (url_resolve(base_url(), node_attr(it->link, "href"), url) == 0) visit(url);
        return;
    default: return;
    }
}

static int key(struct widget *w, const struct key *k)
{
    int line = 40, big = page.r.h - 40;
    (void)w;
    if (now.focus && !(k->mods & (MOD_CTRL | MOD_ALT))) {
        struct control *c = now.focus->extra;
        struct text *t = &c->value;
        char b[4];
        if (k->usage == K_BACKSPACE) {
            if (t->len) t->s[t->len = utf8_prev(t->s, t->len)] = 0;
        } else if (k->ch == '\n' && now.focus->tag != TAG_textarea) {
            submit(now.focus);
            return 1;
        } else if (k->usage == K_ESC) {
            now.focus = NULL;
        } else if (k->ch == '\t') {             /* to the next field */
            struct node *n = now.focus;
            while ((n = node_after(n, now.doc->body)) != NULL)
                if (n->tag == TAG_input && ((struct control *)n->extra)->kind <= CTL_PASSWORD) break;
            now.focus = n;
        } else if (k->ch >= ' ' || k->ch == '\n') {
            text_add(t, b, utf8_put(b, k->ch));
        } else {
            goto scroll;
        }
        widget_dirty(&page);
        return 1;
    }
scroll:
    if (k->mods & (MOD_CTRL | MOD_ALT)) return 0;
    switch (k->usage) {
    case K_UP: scroll_to(bar->pos - line); return 1;
    case K_DOWN: scroll_to(bar->pos + line); return 1;
    case K_PGUP: scroll_to(bar->pos - big); return 1;
    case K_PGDN: scroll_to(bar->pos + big); return 1;
    case K_HOME: scroll_to(0); return 1;
    case K_END: scroll_to(1 << 28); return 1;
    case K_BACKSPACE: back(NULL); return 1;
    case K_LEFT: case K_RIGHT:
        now.x += k->usage == K_LEFT ? -line : line;
        if (!now.layout || now.x > now.layout->w - page.r.w) now.x = now.layout ? now.layout->w - page.r.w : 0;
        if (now.x < 0) now.x = 0;
        widget_dirty(&page);
        return 1;
    default: break;
    }
    if (k->ch == ' ') {
        scroll_to(bar->pos + (k->mods & MOD_SHIFT ? -big : big));
        return 1;
    }
    return 0;
}

static void paste(struct widget *w, const char *s, int len)
{
    (void)w;
    if (!now.focus) return;
    text_add(&((struct control *)now.focus->extra)->value, s, len);
    widget_dirty(&page);
}

static int window_key(struct window *w, const struct key *k)
{
    if ((k->mods & MOD_ALT) && k->usage == K_LEFT) back(NULL);
    else if ((k->mods & MOD_ALT) && k->usage == K_RIGHT) forward(NULL);
    else if (k->usage == K_F5 || ((k->mods & MOD_CTRL) && k->ch == 'r')) reload(NULL);
    else if ((k->mods & MOD_CTRL) && k->ch == 'l') {
        widget_focus(&address->w);
        address->mark = 0;
        address->at = address->len;
        widget_dirty(&address->w);
    } else if ((k->mods & MOD_CTRL) && k->ch == 'v' && w->focus == &page) ui_paste(&page);
    else if ((k->mods & MOD_CTRL) && k->ch == 'q') ui_quit(0);
    else return 0;
    return 1;
}

static void describe(struct widget *w, struct text *t)
{
    int i;
    text_printf(t, "  page \"%.500s\" %d %d %d %d%s\n", now.url, w->r.x, w->r.y, w->r.w, w->r.h, loading ? " loading" : "");
    if (!now.layout) return;
    text_printf(t, "  size %d %d at %d\n", now.layout->w, now.layout->h, bar->pos);
    for (i = 0; i < now.layout->n; i++) {
        const struct item *it = &now.layout->item[i];
        int y = it->y - bar->pos, x = it->x - now.x;
        if (y + it->h <= 0 || y >= w->r.h || it->kind == I_RECT) continue;
        x += w->r.x;
        y += w->r.y;
        if (it->kind == I_TEXT) text_printf(t, "  %s \"%.*s\" %d %d %d %d\n", it->link ? "link" : "words", it->len > 300 ? 300 : it->len, it->text, x, y, it->w, it->h);
        else if (it->kind == I_IMAGE) text_printf(t, "  image %d %d %d %d%s\n", x, y, it->w, it->h, it->node->extra && ((struct picture *)it->node->extra)->state == PIC_READY ? " ready" : "");
        else {
            const struct control *k = it->node->extra;
            const char *v = k->kind == CTL_BUTTON ? node_attr(it->node, "value") : k->value.s;
            text_printf(t, "  %s \"%.200s\" %d %d %d %d%s\n", k->kind == CTL_BUTTON ? "submit" : k->kind == CTL_CHECK || k->kind == CTL_RADIO ? "check" : "input",
                        v ? v : "", x, y, it->w, it->h, it->node == now.focus ? " focused" : k->checked ? " checked" : "");
        }
    }
    text_printf(t, "  status \"%.300s\" %d %d %d %d\n", message, status.r.x, status.r.y, status.r.w, status.r.h);
}

static void bar_moved(struct scrollbar *b)
{
    (void)b;
    widget_dirty(&page);
}

static void layout(struct window *w)
{
    int old = page.r.w;
    back_button->w.r = rect_make(6, 4, 30, 26);
    forward_button->w.r = rect_make(40, 4, 30, 26);
    reload_button->w.r = rect_make(74, 4, 60, 26);
    address->w.r = rect_make(140, 4, w->w - 146, 26);
    page.r = rect_make(0, BAR_H, w->w - SCROLLBAR_W, w->h - BAR_H - STATUS_H);
    bar->w.r = rect_make(w->w - SCROLLBAR_W, BAR_H, SCROLLBAR_W, page.r.h);
    status.r = rect_make(0, w->h - STATUS_H, w->w, STATUS_H);
    if (old != page.r.w && now.doc) {
        restyle();
        lay_out();
    } else {
        scroll_to(bar->pos);
    }
}

int main(int argc, char **argv)
{
    char url[URL_MAX];
    now.wanted_y = -1;
    ui_min_size(320, 200);
    win = ui_window("Browser", 820, 600, 0);
    back_button = ui_button(win, "\342\206\220", back, NULL);
    forward_button = ui_button(win, "\342\206\222", forward, NULL);
    reload_button = ui_button(win, "Reload", reload, NULL);
    address = ui_field(win, entered);
    bar = ui_scrollbar(win, bar_moved);
    page.draw = draw;
    page.key = key;
    page.mouse = mouse;
    page.paste = paste;
    page.describe = describe;
    page.focusable = 1;
    widget_add(win, &page);
    status.draw = draw_status;
    widget_add(win, &status);
    win->layout = layout;
    win->key = window_key;
    update_buttons();
    ui_layout(win);
    url_guess(argc > 1 ? argv[1] : HOME, url);
    field_set(address, url);
    visit(url);
    return ui_run();
}
