/* The window server, /bin/desktop: owns the screen, the keyboard and the
 * mouse, and gives programs windows to draw in (desktop/docs/PROTOCOL.md).
 * It never waits for a program: whatever cannot be sent now stays queued. */
#include "wm.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define FRAME_US 16000          /* at most one repaint per this time */
#define REPEAT_DELAY_US 400000
#define REPEAT_US 33000
#define DOUBLE_US 400000
#define WINDOW_MAX 4096         /* pixels, each way */
#define QUEUE_MAX (4 << 20)     /* a program that lets this much pile up is cut off */

struct win *focused;
struct keymap keymap;

static struct client *clients[MAX_CLIENTS];
static struct client *owner;            /* has the screen for itself (C_TAKEOVER) */
static char *clip;                      /* the clipboard */
static int clip_len;
static int listener, running = 1, serials;

unsigned long long now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long long)t.tv_sec * 1000000u + (unsigned)t.tv_nsec / 1000u;
}

/* ---- windows and focus ---- */

static void tell(struct win *w, int type, int a, int b, int c, int d, int e)
{
    conn_send(&w->cl->c, type, w->id, a, b, c, d, e, NULL, 0);
}

static struct { int usage, ch; unsigned long long when; } repeat;    /* the key held down */

void focus_win(struct win *w)
{
    if (w == focused) return;
    repeat.usage = 0;
    if (focused) {
        win_damage_title(focused);
        tell(focused, S_FOCUS, 0, 0, 0, 0, 0);
    }
    focused = w;
    if (w) {
        win_damage_title(w);
        damage(outer(w));               /* the edge changes colour too */
        tell(w, S_FOCUS, 1, 0, 0, 0, 0);
    }
    panel_changed();
}

void focus_top(void)
{
    struct win *w = nstack ? stack[nstack - 1] : NULL;
    focus_win(w && !w->hidden ? w : NULL);
}

void win_hide(struct win *w, int hidden)
{
    int i;
    if (w->hidden == hidden) return;
    damage(outer(w));
    w->hidden = hidden;
    panel_changed();
    if (!hidden) return;
    for (i = 0; stack[i] != w; i++) {}      /* hidden ones lie at the bottom */
    memmove(&stack[1], &stack[0], (size_t)i * sizeof *stack);
    stack[0] = w;
    if (focused == w) focus_top();
}

void win_ask_close(struct win *w) { tell(w, S_CLOSE, 0, 0, 0, 0, 0); }

void win_ask_size(struct win *w, int width, int height)
{
    if (width < w->min_w) width = w->min_w;
    if (height < w->min_h) height = w->min_h;
    if (width == w->r.w && height == w->r.h) return;
    win_place(w, rect_make(w->r.x, w->r.y, width, height));
    tell(w, S_RESIZE, width, height, 0, 0, 0);
}

void win_maximize(struct win *w)
{
    struct rect r = work_area();
    if (w->flags & (WIN_FIXED | WIN_FULLSCREEN)) return;
    if (w->maximized) {
        r = w->before;
        w->maximized = 0;
    } else {
        w->before = w->r;
        w->maximized = 1;
        r = rect_make(r.x + 1, r.y + TITLE_H, r.w - 2, r.h - TITLE_H - 1);
    }
    win_place(w, rect_make(r.x, r.y, w->r.w, w->r.h));
    win_ask_size(w, r.w, r.h);
}

static struct win *find_win(struct client *cl, int id)
{
    int i;
    for (i = 0; i < nstack; i++)
        if (stack[i]->cl == cl && stack[i]->id == id) return stack[i];
    return NULL;
}

/* What the mouse is doing with a window */
static struct {
    struct win *w;
    int what;                   /* HIT_CONTENT, HIT_TITLE, HIT_EDGE + n; 0: nothing */
    int x, y;                   /* where it began */
    struct rect r;              /* w->r then */
    int buttons;                /* held */
} grab;
static struct win *hover;

static struct { struct client *to; int serial, next, serials[MAX_WINDOWS], n; unsigned long long deadline; } dump;
static void dump_next(void);

static void win_free(struct win *w)
{
    int i;
    if (!w->hidden) damage(outer(w));
    for (i = 0; stack[i] != w; i++) {}
    memmove(&stack[i], &stack[i + 1], (size_t)(nstack - 1 - i) * sizeof *stack);
    nstack--;
    if (grab.w == w) grab.w = NULL, grab.what = 0;
    if (hover == w) hover = NULL;
    if (w->buf) munmap(w->buf, w->buf_len);
    if (focused == w) {
        focused = NULL;
        focus_top();
    }
    free(w);
    panel_changed();
}

/* The buffer whose descriptor the program has just passed */
static int take_buffer(struct client *cl, int w, int h, color **px, size_t *len)
{
    int fd = recvfd(cl->c.fd);
    void *p;

    if (fd < 0) return -1;
    if (w < 1 || h < 1 || w > WINDOW_MAX || h > WINDOW_MAX) {
        close(fd);
        return -1;
    }
    *len = (size_t)w * (size_t)h * 4;
    p = mmap(NULL, *len, PROT_READ, MAP_SHARED, fd, 0);     /* fails if the object is smaller */
    close(fd);
    if (p == MAP_FAILED) return -1;
    *px = p;
    return 0;
}

static void set_title(struct win *w, const char *text)
{
    strncpy(w->title, text, sizeof w->title - 1);
    win_damage_title(w);
    panel_changed();
}

static int within(int v, int least, int most) { return v < least ? least : v > most ? most : v; }

static void create(struct client *cl, const struct wmsg *m, const char *title)
{
    struct win *w = calloc(1, sizeof *w);
    struct rect area = work_area();

    if (!w || nstack == MAX_WINDOWS || !m->win || find_win(cl, m->win) || take_buffer(cl, m->a, m->b, &w->buf, &w->buf_len) < 0) {
        free(w);
        cl->c.dead = 1;
        return;
    }
    w->cl = cl;
    w->id = m->win;
    w->bw = m->a;
    w->bh = m->b;
    w->flags = m->c;
    w->min_w = within(m->d, 80, WINDOW_MAX);
    w->min_h = within(m->e, 40, WINDOW_MAX);
    w->serial = ++serials;
    /* Each a little below and to the right of the one before, as far as it fits */
    w->r = rect_make(40 + serials % 8 * 34, TITLE_H + 20 + serials % 8 * 30, w->bw, w->bh);
    if (w->r.x + w->r.w > area.w) w->r.x = area.w - w->r.w > 1 ? area.w - w->r.w - 1 : 1;
    if (w->r.y + w->r.h > area.h) w->r.y = area.h - w->r.h > TITLE_H ? area.h - w->r.h - 1 : TITLE_H;
    stack[nstack++] = w;
    set_title(w, title);
    damage(outer(w));
    focus_win(w);
    if (!(w->flags & (WIN_FIXED | WIN_FULLSCREEN)) && (w->bw > area.w || w->bh > area.h - TITLE_H)) win_maximize(w);
}

static void new_buffer(struct client *cl, struct win *w, const struct wmsg *m)
{
    color *px;
    size_t len;
    if (take_buffer(cl, m->a, m->b, &px, &len) < 0) {
        cl->c.dead = 1;
        return;
    }
    damage(outer(w));
    munmap(w->buf, w->buf_len);
    w->buf = px;
    w->buf_len = len;
    w->bw = m->a;
    w->bh = m->b;
    if (w->flags & WIN_FIXED) w->r.w = w->bw, w->r.h = w->bh;
    if (!w->hidden) damage(outer(w));
}

/* ---- running programs ---- */

void spawn(const char *command)
{
    char line[256], *argv[16], *p = line;
    int argc = 0, sig;
    pid_t pid;

    if (!command) {
        running = 0;
        return;
    }
    strncpy(line, command, sizeof line - 1);
    line[sizeof line - 1] = 0;
    while (argc < 15) {
        while (*p == ' ') *p++ = 0;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ') p++;
    }
    argv[argc] = NULL;
    if (!argc) return;
    pid = fork();
    if (pid == 0) {
        for (sig = 1; sig < 32; sig++) signal(sig, SIG_DFL);    /* what is ignored would stay so */
        execvp(argv[0], argv);
        fprintf(stderr, "desktop: %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    if (pid < 0) fprintf(stderr, "desktop: cannot start %s: %s\n", argv[0], strerror(errno));
}

/* ---- description of everything on the screen, for tests ---- */

static void answer(struct client *cl, const char *text, int last)
{
    conn_send(&cl->c, S_TEXT, 0, last, 0, 0, 0, 0, text, (int)strlen(text));
}

/* Ask the windows one after the other, so that the answers come in order. */
static void dump_next(void)
{
    while (dump.to) {
        struct win *w = NULL;
        char head[200];
        int i;
        if (dump.next == dump.n) {
            answer(dump.to, "end\n", 1);
            dump.to = NULL;
            return;
        }
        for (i = 0; i < nstack; i++)
            if (stack[i]->serial == dump.serials[dump.next]) w = stack[i];
        dump.next++;
        if (!w) continue;
        snprintf(head, sizeof head, "window \"%s\" %d %d %d %d%s%s\n", w->title, w->r.x, w->r.y, w->r.w, w->r.h,
                 w == focused ? " focused" : "", w->hidden ? " hidden" : "");
        answer(dump.to, head, 0);
        dump.serial++;
        dump.deadline = now_us() + 3000000;
        tell(w, S_DESCRIBE, dump.serial, 0, 0, 0, 0);
        return;
    }
}

static void dump_start(struct client *cl)
{
    static char text[8192];
    int i, n;

    if (dump.to) {
        answer(cl, "busy\n", 1);
        return;
    }
    n = snprintf(text, 200, "screen %d %d pointer %d %d\n", screen.w, screen.h, pointer_x, pointer_y);
    panel_describe(text + n, (int)sizeof text - n);
    answer(cl, text, 0);
    dump.to = cl;
    dump.next = 0;
    dump.n = nstack;
    for (i = 0; i < nstack; i++) dump.serials[i] = stack[nstack - 1 - i]->serial;   /* top first */
    dump_next();
}

/* Commands of wmctl */
static void command(struct client *cl, char *line)
{
    char text[200];
    char *arg = strchr(line, ' ');
    int i;

    if (arg) *arg++ = 0;
    else arg = line + strlen(line);
    if (!strcmp(line, "dump")) {
        dump_start(cl);
        return;
    }
    strcpy(text, "ok\n");
    if (!strcmp(line, "stats")) {
        snprintf(text, sizeof text, "frames %u pixels %u last_us %u max_us %u total_us %llu\n", stats.frames,
                 stats.pixels, stats.last_us, stats.max_us, stats.total_us);
        memset(&stats, 0, sizeof stats);
    } else if (!strcmp(line, "layout") && keymap_layout(arg) >= 0) {
        keymap.layout = keymap_layout(arg);
        panel_changed();
    } else if (!strcmp(line, "run") && *arg) {
        spawn(arg);
    } else if (!strcmp(line, "repaint")) {
        damage(rect_make(0, 0, screen.w, screen.h));
    } else if (!strcmp(line, "close")) {
        for (i = 0; i < nstack; i++)
            if (!strcmp(stack[i]->title, arg)) win_ask_close(stack[i]);
    } else if (!strcmp(line, "quit")) {
        running = 0;
    } else {
        strcpy(text, "unknown command\n");
    }
    answer(cl, text, 1);
}

/* ---- programs ---- */

static void message(struct client *cl, const struct wmsg *m, char *payload)
{
    struct win *w = find_win(cl, m->win);

    switch (m->type) {
    case C_CREATE: create(cl, m, payload); break;
    case C_BUFFER: if (w) new_buffer(cl, w, m); break;
    case C_DAMAGE:
        if (w && !w->hidden)
            damage(rect_and(rect_make(w->r.x + within(m->a, 0, WINDOW_MAX), w->r.y + within(m->b, 0, WINDOW_MAX),
                                      within(m->c, 0, WINDOW_MAX), within(m->d, 0, WINDOW_MAX)), w->r));
        break;
    case C_TITLE: if (w) set_title(w, payload); break;
    case C_DESTROY: if (w) win_free(w); break;
    case C_CLIP_SET: {
        char *p = malloc((size_t)m->len + 1);
        if (!p) break;
        memcpy(p, payload, (size_t)m->len + 1);
        free(clip);
        clip = p;
        clip_len = m->len;
        break;
    }
    case C_CLIP_GET: conn_send(&cl->c, S_CLIP, m->win, 0, 0, 0, 0, 0, clip, clip_len); break;
    case C_TAKEOVER:
        if (owner) {
            cl->c.dead = 1;
            break;
        }
        owner = cl;
        repeat.usage = 0;
        conn_send(&cl->c, S_TAKEOVER, 0, 0, 0, 0, 0, 0, NULL, 0);
        break;
    case C_DESCRIBE:
        if (dump.to && m->a == dump.serial) {
            answer(dump.to, payload, 0);
            dump_next();
        }
        break;
    case C_COMMAND: command(cl, payload); break;
    default: cl->c.dead = 1; break;
    }
}

static void button(int n, int down);
static unsigned char held[256];         /* keys */

/* Another program has had the input devices: what was held down then may have been let go. */
static void let_go(void)
{
    int i;
    for (i = 0; i < 3; i++) if (grab.buttons >> i & 1) button(i, 0);
    memset(held, 0, sizeof held);
    keymap.mods = 0;
}

static void client_free(struct client *cl)
{
    int i;
    for (i = nstack - 1; i >= 0; i--)
        if (stack[i]->cl == cl) {
            cl->c.dead = 1;
            win_free(stack[i]);
            i = nstack;                 /* the stack has changed: begin again */
        }
    if (owner == cl) {                  /* the screen is ours again */
        owner = NULL;
        dev_retake();
        let_go();
        damage(rect_make(0, 0, screen.w, screen.h));
    }
    if (dump.to == cl) dump.to = NULL;
    conn_free(&cl->c);
    free(cl);
}

static void welcome(void)
{
    int fd, i;
    while ((fd = accept(listener, NULL, NULL)) >= 0) {
        struct client *cl = calloc(1, sizeof *cl);
        for (i = 0; i < MAX_CLIENTS && clients[i]; i++) {}
        if (!cl || i == MAX_CLIENTS) {
            free(cl);
            close(fd);
            continue;
        }
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        conn_init(&cl->c, fd);
        clients[i] = cl;
    }
}

/* ---- mouse ---- */

static void mouse_to(struct win *w, int kind, int detail)
{
    tell(w, S_MOUSE, pointer_x - w->r.x, pointer_y - w->r.y, kind, detail, keymap.mods);
}

static void motion(void)
{
    int dx = pointer_x - grab.x, dy = pointer_y - grab.y, what;
    struct win *w;
    struct rect r;

    if (grab.what == HIT_CONTENT) {
        mouse_to(grab.w, M_MOVE, 0);
        return;
    }
    if (grab.what == HIT_TITLE) {
        r = grab.r;
        r.x += dx;
        r.y += dy;
        if (r.y < TITLE_H) r.y = TITLE_H;
        if (r.y > screen.h - PANEL_H) r.y = screen.h - PANEL_H;
        if (grab.w->maximized && (dx || dy)) return;
        win_place(grab.w, r);
        return;
    }
    if (grab.what > HIT_EDGE) return;       /* the size changes when the button is let go */
    if (menu_is_open()) menu_hover(pointer_x, pointer_y);
    w = hit_test(pointer_x, pointer_y, &what);
    if (what != HIT_CONTENT) w = NULL;
    if (hover && hover != w) mouse_to(hover, M_LEAVE, 0);
    hover = w;
    if (w) mouse_to(w, M_MOVE, 0);
}

/* A frame on the screen that shows the size to come */
static struct rect rubber;

static struct rect resized(void)
{
    struct rect r = grab.r;
    int e = grab.what - HIT_EDGE, dx = pointer_x - grab.x, dy = pointer_y - grab.y;
    if (e & 1) dx = r.w - dx < grab.w->min_w ? r.w - grab.w->min_w : dx, r.x += dx, r.w -= dx;
    if (e & 2) r.w = r.w + dx < grab.w->min_w ? grab.w->min_w : r.w + dx;
    if (e & 4) dy = r.h - dy < grab.w->min_h ? r.h - grab.w->min_h : dy, r.y += dy, r.h -= dy;
    if (e & 8) r.h = r.h + dy < grab.w->min_h ? grab.w->min_h : r.h + dy;
    return r;
}

static void damage_frame(struct rect r)
{
    damage(rect_make(r.x, r.y, r.w, 2));
    damage(rect_make(r.x, r.y + r.h - 2, r.w, 2));
    damage(rect_make(r.x, r.y, 2, r.h));
    damage(rect_make(r.x + r.w - 2, r.y, 2, r.h));
}

static void button(int n, int down)
{
    static unsigned long long last_click;
    static struct win *last_win;
    int what;
    struct win *w;

    if (!down) {
        grab.buttons &= ~(1 << n);
        if (grab.what == HIT_CONTENT) mouse_to(grab.w, M_UP, n);
        if (grab.buttons) return;
        if (grab.what > HIT_EDGE) {
            struct rect r = resized();
            damage_frame(rubber);
            rubber.w = 0;
            win_place(grab.w, rect_make(r.x, r.y, grab.w->r.w, grab.w->r.h));
            win_ask_size(grab.w, r.w, r.h);
        }
        grab.what = 0;
        grab.w = NULL;
        motion();
        return;
    }
    grab.buttons |= 1 << n;
    if (grab.what == HIT_CONTENT) {         /* one more button */
        mouse_to(grab.w, M_DOWN, n);
        return;
    }
    if (grab.what) return;
    w = hit_test(pointer_x, pointer_y, &what);
    if (what == HIT_MENU) {
        menu_click(pointer_x, pointer_y);
        return;
    }
    if (what == HIT_PANEL) {
        panel_click(pointer_x, pointer_y);
        return;
    }
    menu_open(0);
    if (!w) return;
    win_raise(w);
    focus_win(w);
    grab.x = pointer_x;
    grab.y = pointer_y;
    grab.r = w->r;
    if (what == HIT_CONTENT) {
        grab.w = w;
        grab.what = what;
        mouse_to(w, M_DOWN, n);
    } else if (n == 0) {
        if (what == HIT_CLOSE) win_ask_close(w);
        else if (what == HIT_MAX) win_maximize(w);
        else if (what == HIT_MIN) win_hide(w, 1);
        else if (what == HIT_TITLE && last_win == w && now_us() - last_click < DOUBLE_US) win_maximize(w);
        else {
            grab.w = w;
            grab.what = what;
            rubber.w = 0;
        }
        last_click = what == HIT_TITLE ? now_us() : 0;
        last_win = w;
    }
}

/* ---- keyboard ---- */

static void next_window(void)
{
    if (nstack < 2) return;
    /* the one at the bottom comes up; repeated, this visits them all */
    win_hide(stack[0], 0);
    win_raise(stack[0]);
    focus_top();
}

/* text: what the host says that the key types, or -1 */
static void key(int usage, int down, long text)
{
    unsigned c = keymap_key(&keymap, usage, down);
    int mods = keymap.mods;

    if (usage > 255 || (down && held[usage])) return;   /* the host may repeat keys: we do that */
    if (down && text >= 0) {
        c = (unsigned)text;
        mods = keymap_told(&keymap, c);
    }
    held[usage] = (unsigned char)down;
    repeat.usage = 0;
    if (down) {
        if (menu_key(usage)) return;
        if ((mods & MOD_ALT) && usage == K_TAB) {
            next_window();
            return;
        }
        if ((mods & MOD_ALT) && usage == K_F4) {
            if (focused) win_ask_close(focused);
            return;
        }
        if ((mods & MOD_CTRL) && usage == K_ESC) {
            menu_open(1);
            return;
        }
    }
    if (!focused) return;
    tell(focused, S_KEY, usage, (int)c, mods, down, 0);
    if (down && usage < 0xe0 && usage != K_CAPS) {
        repeat.usage = usage;
        repeat.ch = (int)c;
        repeat.when = now_us() + REPEAT_DELAY_US;
    }
}

static int signed12(unsigned v) { return (int)((v & 0xfff) ^ 0x800) - 0x800; }

/* Everything there is; movements are joined, so a slow repaint never lags behind the hand. */
static void input(void)
{
    static long text = -1;              /* of the key to come */
    unsigned ev[64];
    int n, i, x = pointer_x, y = pointer_y, moved = 0;

    while ((n = dev_read_input(ev, 64)) > 0)
        for (i = 0; i <= n; i++) {
            unsigned type = i < n ? ev[i] >> 24 : 0, v = i < n ? ev[i] : 0;
            if (type == 3) {                                /* N2D_EV_MOUSE_MOVE */
                x += signed12(v >> 12);
                y += signed12(v);
                x = x < 0 ? 0 : x >= screen.w ? screen.w - 1 : x;
                y = y < 0 ? 0 : y >= screen.h ? screen.h - 1 : y;
                moved = 1;
                text = -1;
                continue;
            }
            if (moved) {
                pointer_move(x, y);
                motion();
                moved = 0;
            }
            if (type == 1 || type == 2) key((int)(v & 0xffff), type == 1, text);
            else if (type == 4 && (v & 0xff) < 3) button((int)(v & 0xff), (v & 0x100) != 0);
            else if (type == 5) {
                int what;
                struct win *w = hit_test(pointer_x, pointer_y, &what);
                if (what == HIT_CONTENT) mouse_to(w, M_WHEEL, (int)((v & 0xff) ^ 0x80) - 0x80);
            }
            if (i == n) continue;                           /* that was no event */
            text = -1;
            if (type == 6) {                                /* N2D_EV_KEY_TEXT */
                unsigned c = v & 0x1fffff;
                if (c == 0 || (c >= ' ' && c != 127 && c < 0xd800) || (c >= 0xe000 && c < 0x110000)) text = (long)c;
            }
        }
    if (grab.what > HIT_EDGE) {
        struct rect r = resized();
        r = rect_make(r.x - 1, r.y - TITLE_H, r.w + 2, r.h + TITLE_H + 1);
        if (rubber.w && memcmp(&r, &rubber, sizeof r)) damage_frame(rubber);
        if (memcmp(&r, &rubber, sizeof r)) damage_frame(r);
        rubber = r;
    }
}

/* ---- main loop ---- */

static void nothing(int sig) { (void)sig; }

static int serve(void)
{
    const char *name = getenv("N2D_DISPLAY");
    struct sockaddr_un a;
    int fd = socket(AF_LOCAL, SOCK_STREAM, 0);

    memset(&a, 0, sizeof a);
    a.sun_family = AF_LOCAL;
    strncpy(a.sun_path, name && *name ? name : WM_SOCKET, sizeof a.sun_path - 1);
    if (fd < 0 || bind(fd, (const struct sockaddr *)&a, sizeof a) < 0 || listen(fd, 8) < 0) {
        fprintf(stderr, "desktop: %s\n", errno == EADDRINUSE ? "already running" : strerror(errno));
        return -1;
    }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    return fd;
}

static int until(unsigned long long when, unsigned long long now) { return when > now ? (int)((when - now + 999) / 1000) : 0; }
static int sooner(int a, int b) { return a < 0 || b < a ? b : a; }

int main(int argc, char **argv)
{
    static struct pollfd p[MAX_CLIENTS + 2];
    static struct client *who[MAX_CLIENTS + 2];
    unsigned long long last_frame = 0;
    int i, n, tty;

    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, nothing);
    settings_read(argc > 1 ? argv[1] : "/etc/desktop.conf");
    listener = serve();
    if (listener < 0 || dev_open(settings.width, settings.height) < 0) return 1;
    tty = open("/dev/tty", O_RDWR);         /* ^C on the console is not for us */
    if (tty >= 0) {
        tty_control(tty, 0);
        close(tty);
    }
    keymap.layout = settings.layout;
    wallpaper_make(screen.w, screen.h);
    pointer_x = screen.w / 2;
    pointer_y = screen.h / 2;
    damage(rect_make(0, 0, screen.w, screen.h));
    autostart();

    while (running) {
        unsigned long long now = now_us();
        int timeout = -1, input_at = -1;

        while (waitpid(-1, NULL, WNOHANG) > 0) {}
        if (!owner) {
            timeout = panel_tick();
            if (repeat.usage) {
                if (now >= repeat.when) {
                    if (focused) tell(focused, S_KEY, repeat.usage, repeat.ch, keymap.mods, 2, 0);
                    repeat.when = now + REPEAT_US;
                }
                timeout = sooner(timeout, until(repeat.when, now));
            }
            if (damaged()) {
                if (now - last_frame >= FRAME_US) {
                    compose();
                    if (rubber.w && grab.what > HIT_EDGE) {
                        gfx_frame(&screen, rubber, 0xffffff);
                        gfx_frame(&screen, rect_make(rubber.x + 1, rubber.y + 1, rubber.w - 2, rubber.h - 2), 0x202020);
                        dev_present();
                    }
                    last_frame = now;
                } else {
                    timeout = sooner(timeout, until(last_frame + FRAME_US, now));
                }
            }
        }
        if (dump.to) {
            if (now >= dump.deadline) {
                answer(dump.to, "  (no answer)\n", 0);
                dump_next();
            }
            timeout = sooner(timeout, until(dump.deadline, now));
        }

        n = 0;
        p[n].fd = listener;
        p[n++].events = POLLIN;
        if (!owner && dev_input_fd() >= 0) {
            input_at = n;
            p[n].fd = dev_input_fd();
            p[n++].events = POLLIN;
        }
        for (i = 0; i < MAX_CLIENTS; i++) {
            if (!clients[i]) continue;
            who[n] = clients[i];
            p[n].fd = clients[i]->c.fd;
            p[n++].events = (short)(POLLIN | (clients[i]->c.out_len ? POLLOUT : 0));
        }
        if (poll(p, (nfds_t)n, timeout) <= 0) continue;
        if (input_at > 0 && p[input_at].revents) input();
        for (i = input_at > 0 ? 2 : 1; i < n; i++) {
            struct client *cl = who[i];
            struct wmsg m;
            char *payload;
            if (p[i].revents & POLLOUT) conn_flush(&cl->c);
            if (!(p[i].revents & ~POLLOUT)) continue;
            conn_fill(&cl->c);
            while (!cl->c.dead && cl->c.out_len <= QUEUE_MAX && conn_next(&cl->c, &m, &payload)) message(cl, &m, payload);
        }
        for (i = 0; i < MAX_CLIENTS; i++)
            if (clients[i] && (clients[i]->c.dead || clients[i]->c.out_len > QUEUE_MAX)) {
                struct client *cl = clients[i];
                clients[i] = NULL;
                client_free(cl);
            }
        if (p[0].revents) welcome();
    }
    for (i = 0; i < MAX_CLIENTS; i++)
        if (clients[i]) {
            struct client *cl = clients[i];
            clients[i] = NULL;
            client_free(cl);
        }
    dev_close();
    return 0;
}
