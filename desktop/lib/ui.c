#include "ui.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_WATCH 16
#define MAX_TIMER 16
#define DOUBLE_MS 400

/* widgets.c */
int popup_key(struct window *win, const struct key *k);
int prompt_key(struct window *win, const struct key *k);
void prompt_place(struct window *win);

static struct conn server;
static int connected, running, status, next_id, min_w, min_h;
static struct window *windows;
static struct widget *paste_to;

static struct { int fd, events; void (*fn)(int, int, void *); void *data; } watch[MAX_WATCH];
static int nwatch;
static struct { unsigned when; void (*fn)(void *); void *data; } timer[MAX_TIMER];
static int ntimer;

unsigned ui_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned)t.tv_sec * 1000u + (unsigned)t.tv_nsec / 1000000u;
}

/* ---- text ---- */

void text_add(struct text *t, const char *s, int len)
{
    if (len < 0) len = (int)strlen(s);
    if (t->len + len + 1 > t->cap) {
        int cap = (t->len + len + 1) * 2 + 64;
        char *p = realloc(t->s, (size_t)cap);
        if (!p) return;
        t->s = p;
        t->cap = cap;
    }
    memcpy(t->s + t->len, s, (size_t)len);
    t->len += len;
    t->s[t->len] = 0;
}

void text_printf(struct text *t, const char *fmt, ...)
{
    char b[1000];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    text_add(t, b, -1);
}

void text_free(struct text *t)
{
    free(t->s);
    memset(t, 0, sizeof *t);
}

/* ---- windows ---- */

static void out_of_memory(void)
{
    fprintf(stderr, "out of memory for a window\n");
    exit(1);
}

/* A new shared buffer; its descriptor goes to the server ahead of the message about it. */
static void new_buffer(struct window *w, int width, int height)
{
    size_t len = (size_t)width * (size_t)height * 4;
    int fd = shm_create(len);
    void *p;

    if (fd < 0) out_of_memory();
    p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) out_of_memory();
    while (sendfd(server.fd, fd) < 0 && errno == EAGAIN) usleep(1000);
    close(fd);
    if (w->s.px) munmap(w->s.px, w->map_len);
    surf_init(&w->s, p, width, height, width);
    w->map_len = len;
    w->w = width;
    w->h = height;
}

static void connect_server(void)
{
    int fd, tries;
    if (connected) return;
    for (tries = 0; (fd = wm_connect()) < 0 && errno == ECONNREFUSED && tries < 20; tries++) usleep(50000);
    if (fd < 0) {
        fprintf(stderr, "cannot reach the desktop: %s\n", strerror(errno));
        exit(1);
    }
    signal(SIGPIPE, SIG_IGN);
    conn_init(&server, fd);
    connected = 1;
}

void ui_min_size(int w, int h)
{
    min_w = w;
    min_h = h;
}

struct window *ui_window(const char *title, int w, int h, int flags)
{
    struct window *win = calloc(1, sizeof *win);

    if (!win) out_of_memory();
    connect_server();
    win->id = ++next_id;
    win->bg = UI_BG;
    win->flags = flags;
    strncpy(win->title, title, sizeof win->title - 1);
    new_buffer(win, w, h);
    gfx_fill(&win->s, rect_make(0, 0, w, h), win->bg);
    conn_send(&server, C_CREATE, win->id, w, h, flags, min_w, min_h, win->title, (int)strlen(win->title));
    win->next = windows;
    windows = win;
    win->exposed = rect_make(0, 0, w, h);
    return win;
}

void ui_window_free(struct window *w)
{
    struct window **pp;
    for (pp = &windows; *pp != w; pp = &(*pp)->next) {}
    *pp = w->next;
    conn_send(&server, C_DESTROY, w->id, 0, 0, 0, 0, 0, NULL, 0);
    munmap(w->s.px, w->map_len);
    free(w);        /* its widgets live as long as the program: few windows ever close alone */
}

void ui_title(struct window *w, const char *title)
{
    if (!strncmp(w->title, title, sizeof w->title - 1)) return;
    strncpy(w->title, title, sizeof w->title - 1);
    conn_send(&server, C_TITLE, w->id, 0, 0, 0, 0, 0, w->title, (int)strlen(w->title));
}

/* ---- widgets ---- */

void widget_add(struct window *win, struct widget *w)
{
    struct widget **pp;
    w->win = win;
    w->next = NULL;
    w->dirty = 1;
    for (pp = &win->widgets; *pp; pp = &(*pp)->next) {}
    *pp = w;
}

void widget_remove(struct widget *w)
{
    struct window *win = w->win;
    struct widget **pp;
    for (pp = &win->widgets; *pp && *pp != w; pp = &(*pp)->next) {}
    if (*pp) *pp = w->next;
    if (win->focus == w) win->focus = NULL;
    if (win->grab == w) win->grab = NULL;
    if (paste_to == w) paste_to = NULL;
    if (!w->hidden) ui_expose(win, w->r);
}

void widget_dirty(struct widget *w) { w->dirty = 1; }

void ui_expose(struct window *win, struct rect r) { win->exposed = rect_or(win->exposed, r); }

void widget_show(struct widget *w, int on)
{
    if (w->hidden == !on) return;
    w->hidden = !on;
    w->dirty = 1;
    if (!on) {
        ui_expose(w->win, w->r);
        if (w->win->grab == w) w->win->grab = NULL;
        if (w->win->focus == w) w->win->focus = NULL;
    }
}

void widget_focus(struct widget *w)
{
    struct window *win = w->win;
    struct widget *old = win->focus;
    if (old == w) return;
    win->focus = w;
    if (old) {
        old->dirty = 1;
        if (old->focus) old->focus(old, 0);
    }
    w->dirty = 1;
    if (w->focus) w->focus(w, win->focused);
}

void ui_layout(struct window *win)
{
    struct widget *w;
    if (win->menubar) win->menubar->w.r = rect_make(0, 0, win->w, MENUBAR_H);
    if (win->layout) win->layout(win);
    prompt_place(win);
    for (w = win->widgets; w; w = w->next) w->dirty = 1;
    win->exposed = rect_make(0, 0, win->w, win->h);
}

static struct rect whole(const struct window *win) { return rect_make(0, 0, win->w, win->h); }

static void paint(struct window *win)
{
    struct widget *w, *v;
    struct rect all = rect_make(0, 0, 0, 0), r;

    if (!rect_empty(win->exposed)) {
        r = rect_and(win->exposed, whole(win));
        /* the background shows only where no widget is: most windows are covered by one or two */
        for (w = win->widgets; w; w = w->next)
            if (!w->hidden && !rect_empty(rect_and(w->r, r))) {
                struct rect c = rect_and(w->r, r);
                w->dirty = 1;
                if (c.w == r.w && c.h == r.h) break;
            }
        if (!w) {
            gfx_fill(&win->s, r, win->bg);
        } else {
            for (; w; w = w->next)
                if (!rect_empty(rect_and(w->r, r))) w->dirty = 1;
        }
        all = r;
        win->exposed.w = 0;
    }
    for (w = win->widgets; w; w = w->next) {
        if (!w->dirty) continue;
        w->dirty = 0;
        r = rect_and(w->r, whole(win));
        if (w->hidden || !w->draw || rect_empty(r)) continue;
        w->drawn = w->r;
        win->s.clip = r;
        w->draw(w, &win->s);
        win->s.clip = whole(win);
        r = rect_and(w->drawn, r);
        for (v = w->next; v; v = v->next)       /* what lies above has been painted over */
            if (!v->hidden && !rect_empty(rect_and(v->r, r))) v->dirty = 1;
        if (rect_empty(r)) continue;
        if (!rect_empty(all) && rect_empty(rect_and(all, r))) {
            conn_send(&server, C_DAMAGE, win->id, all.x, all.y, all.w, all.h, 0, NULL, 0);
            all = r;
        } else {
            all = rect_or(all, r);
        }
    }
    if (!rect_empty(all)) conn_send(&server, C_DAMAGE, win->id, all.x, all.y, all.w, all.h, 0, NULL, 0);
}

/* ---- events ---- */

static struct widget *widget_at(struct window *win, int x, int y)
{
    struct widget *w, *found = NULL;
    for (w = win->widgets; w; w = w->next)
        if (!w->hidden && rect_has(w->r, x, y)) found = w;
    return found;
}

static void on_key(struct window *win, const struct wmsg *m)
{
    struct key k;
    struct widget *w;

    k.usage = m->a;
    k.ch = (unsigned)m->b;
    k.mods = m->c;
    k.down = m->d;
    if (!k.down) return;
    if (popup_key(win, &k) || prompt_key(win, &k)) return;
    if (!win->prompt && win->key && win->key(win, &k)) return;
    if (win->focus && win->focus->key && win->focus->key(win->focus, &k)) return;
    if (k.usage == K_TAB && !(k.mods & (MOD_CTRL | MOD_ALT))) {     /* to the next widget that wants keys */
        for (w = win->focus ? win->focus->next : win->widgets; w; w = w->next)
            if (w->focusable && !w->hidden) break;
        if (!w)
            for (w = win->widgets; w; w = w->next)
                if (w->focusable && !w->hidden) break;
        if (w) widget_focus(w);
    }
}

static void on_mouse(struct window *win, const struct wmsg *m)
{
    static unsigned last;
    static struct widget *last_w;
    struct widget *w = win->grab ? win->grab : widget_at(win, m->a, m->b);
    struct mouse ev;

    memset(&ev, 0, sizeof ev);
    ev.kind = m->c;
    ev.mods = m->e;
    if (ev.kind == M_WHEEL) ev.wheel = m->d;
    else ev.button = m->d;
    if (ev.kind == M_DOWN) {
        win->held |= 1 << m->d;
        ev.clicks = 1;
        if (w && w == last_w && ui_ms() - last < DOUBLE_MS) ev.clicks = 2;
        last = ev.clicks == 2 ? 0 : ui_ms();
        last_w = w;
        if (win->popup && w != (struct widget *)win->popup && w != (struct widget *)win->menubar) {
            ui_popup_close(win);        /* that click only closes the menu */
            return;
        }
        win->grab = w;
        if (w && w->focusable) widget_focus(w);
    } else if (ev.kind == M_UP) {
        win->held &= ~(1 << m->d);
        if (!win->held) win->grab = NULL;
    }
    ev.held = win->held;
    if (!w || !w->mouse) return;
    ev.x = m->a - w->r.x;
    ev.y = m->b - w->r.y;
    w->mouse(w, &ev);
}

static void describe(struct window *win, int serial)
{
    struct text t = { NULL, 0, 0 };
    struct widget *w;
    for (w = win->widgets; w; w = w->next)
        if (!w->hidden && w->describe) w->describe(w, &t);
    conn_send(&server, C_DESCRIBE, win->id, serial, 0, 0, 0, 0, t.s ? t.s : "", t.len);
    text_free(&t);
}

static void on_message(const struct wmsg *m, char *payload)
{
    struct window *win;

    if (m->type == S_CLIP) {
        struct widget *w = paste_to;
        paste_to = NULL;
        if (w && w->paste && m->len) w->paste(w, payload, m->len);
        return;
    }
    for (win = windows; win && win->id != m->win; win = win->next) {}
    if (!win) return;
    switch (m->type) {
    case S_KEY: on_key(win, m); break;
    case S_MOUSE: on_mouse(win, m); break;
    case S_FOCUS:
        win->focused = m->a;
        if (win->focus) {
            win->focus->dirty = 1;
            if (win->focus->focus) win->focus->focus(win->focus, m->a);
        }
        break;
    case S_RESIZE:
        new_buffer(win, m->a, m->b);
        ui_layout(win);
        paint(win);
        conn_send(&server, C_BUFFER, win->id, win->w, win->h, 0, 0, 0, NULL, 0);
        break;
    case S_CLOSE:
        if (win->close) win->close(win);
        else ui_quit(0);
        break;
    case S_DESCRIBE: describe(win, m->a); break;
    default: break;
    }
}

void ui_watch(int fd, int events, void (*fn)(int fd, int revents, void *data), void *data)
{
    int i;
    for (i = 0; i < nwatch && watch[i].fd != fd; i++) {}
    if (!events) {
        if (i < nwatch) watch[i] = watch[--nwatch];
        return;
    }
    if (i == MAX_WATCH) return;
    if (i == nwatch) nwatch++;
    watch[i].fd = fd;
    watch[i].events = events;
    watch[i].fn = fn;
    watch[i].data = data;
}

void ui_timer(int ms, void (*fn)(void *data), void *data)
{
    int i;
    for (i = 0; i < ntimer && (timer[i].fn != fn || timer[i].data != data); i++) {}
    if (ms < 0) {
        if (i < ntimer) timer[i] = timer[--ntimer];
        return;
    }
    if (i == MAX_TIMER) return;
    if (i == ntimer) ntimer++;
    timer[i].when = ui_ms() + (unsigned)ms;
    timer[i].fn = fn;
    timer[i].data = data;
}

static int run_timers(void)
{
    int i, timeout = -1;
    unsigned now = ui_ms();
    for (i = 0; i < ntimer; i++)
        if ((int)(timer[i].when - now) <= 0) {
            void (*fn)(void *) = timer[i].fn;
            void *data = timer[i].data;
            timer[i] = timer[--ntimer];
            fn(data);
            i = -1;                     /* the table may be another one now */
        }
    for (i = 0; i < ntimer; i++) {
        int left = (int)(timer[i].when - now);
        if (left < 0) left = 0;
        if (timeout < 0 || left < timeout) timeout = left;
    }
    return timeout;
}

void ui_quit(int code)
{
    running = 0;
    status = code;
}

int ui_run(void)
{
    struct pollfd p[MAX_WATCH + 1];
    struct wmsg m;
    char *payload;
    struct window *win;
    int i, k, n;

    for (win = windows; win; win = win->next) ui_layout(win);
    for (running = 1; running;) {
        int timeout = run_timers();
        if (!running) break;
        for (win = windows; win; win = win->next) paint(win);
        n = nwatch;
        for (i = 0; i < n; i++) {
            p[i].fd = watch[i].fd;
            p[i].events = (short)watch[i].events;
        }
        p[n].fd = server.fd;
        p[n].events = (short)(POLLIN | (server.out_len ? POLLOUT : 0));
        if (poll(p, (nfds_t)(n + 1), timeout) <= 0) {
            while (waitpid(-1, NULL, WNOHANG) > 0) {}
            continue;
        }
        if (p[n].revents & POLLOUT) conn_flush(&server);
        if (p[n].revents & ~POLLOUT) {
            conn_fill(&server);
            while (running && conn_next(&server, &m, &payload)) on_message(&m, payload);
            if (server.dead) return 1;          /* the desktop is gone */
        }
        for (i = 0; i < n && running; i++) {
            if (!p[i].revents) continue;
            for (k = 0; k < nwatch && watch[k].fd != p[i].fd; k++) {}
            if (k < nwatch) watch[k].fn(p[i].fd, p[i].revents, watch[k].data);
        }
    }
    while (server.out_len && !server.dead) {    /* a last copy to the clipboard, say */
        p[0].fd = server.fd;
        p[0].events = POLLOUT;
        if (poll(p, 1, 1000) <= 0) break;
        conn_flush(&server);
    }
    return status;
}

void ui_copy(const char *s, int len)
{
    if (len > 0 && len <= WM_MAX_PAYLOAD) conn_send(&server, C_CLIP_SET, 0, 0, 0, 0, 0, 0, s, len);
}

void ui_paste(struct widget *w)
{
    paste_to = w;
    conn_send(&server, C_CLIP_GET, 0, 0, 0, 0, 0, 0, NULL, 0);
}

void ui_spawn(const char *program, const char *arg)
{
    pid_t pid = fork();
    int sig;
    if (pid) return;
    for (sig = 1; sig < 32; sig++) signal(sig, SIG_DFL);
    if (arg) execlp(program, program, arg, (char *)NULL);
    else execlp(program, program, (char *)NULL);
    fprintf(stderr, "cannot run %s: %s\n", program, strerror(errno));
    _exit(127);
}
