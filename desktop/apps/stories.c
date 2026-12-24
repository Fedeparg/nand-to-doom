/* stories [-seed N] [HOW IT BEGINS...]: a window where the small language model writes stories.
 *
 * The model is not in here: llm (user/llm) runs as a child, and what it prints arrives through a
 * pipe, a token at a time. One token takes it a tenth of a second, and the window goes on
 * answering meanwhile. The same seed and beginning give the same story, as with `llm -seed N`. */
#include "../lib/ui.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BEGINNING "Once upon a time"
#define PAD 14
#define MAX_TEXT 16384                  /* llm stops long before: its context holds 256 tokens */

static struct window *win;
static struct label *question, *state;
static struct field *begin;
static struct button *write_it, *stop_it, *another;
static struct scrollbar *bar;
static struct widget page;

static unsigned seed;
static pid_t child;                     /* 0: nobody is writing */
static int from_child;

static char text[MAX_TEXT];
static int len;
static int line[MAX_TEXT + 1], nlines;  /* where each line on the page begins */
static int top, changed;                /* first line shown; first one that is not yet drawn as it is now */

/* ---- the page ---- */

static int line_h(void) { return font_get(F_20)->height + 4; }
static int rows(void) { return (page.r.h - 2 * PAD) / line_h(); }

/* Where the line that begins at a ends; *next is where the following one begins, -1 after the last. */
static int line_end(int a, int *next)
{
    const char *nl = memchr(text + a, '\n', (size_t)(len - a));
    int stop = nl ? (int)(nl - text) : len, room = page.r.w - 2 * PAD, end, i;

    end = a + font_fit(font_get(F_20), text + a, stop - a, room > 0 ? room : 0);
    if (end >= stop) {
        *next = nl ? stop + 1 : -1;
        return stop;
    }
    for (i = end; i > a && text[i] != ' '; i--) {}
    if (i > a) {                        /* between two words */
        *next = i + 1;
        return i;
    }
    if (end == a) {
        utf8_next(text + a, stop - a, &i);
        end += i;
    }
    *next = end;                        /* a word wider than the page */
    return end;
}

static void scroll_to(int to)
{
    int old = top;
    scrollbar_set(bar, nlines, rows(), to);
    top = bar->pos;
    if (top != old) changed = 0;
    widget_dirty(&page);
}

static void bar_moved(struct scrollbar *b)
{
    top = b->pos;
    changed = 0;
    widget_dirty(&page);
}

/* Breaks the text into lines again, from this one on, and stays at the end if the end was in sight. */
static void wrap(int from)
{
    int next, at_end = top + rows() >= nlines;

    if (from >= nlines) from = nlines ? nlines - 1 : 0;
    nlines = from;
    for (next = from ? line[from] : 0; next >= 0;) {
        line[nlines++] = next;
        line_end(next, &next);
    }
    if (from < changed) changed = from;
    scroll_to(at_end ? nlines : top);
}

static void add(const char *s, int n)
{
    if (n > MAX_TEXT - len) n = MAX_TEXT - len;
    memcpy(text + len, s, (size_t)n);
    len += n;
    wrap(nlines - 1);                   /* only its last line can become another one */
}

static void draw(struct widget *w, struct surf *s)
{
    const struct font *f = font_get(F_20);
    int first = w->full || changed < top ? 0 : changed - top, i, n = rows(), next;
    int x = w->r.x + PAD, y = w->r.y + PAD + first * line_h();
    struct rect left;

    if (!first) y = w->r.y;
    left = rect_make(w->r.x, y, w->r.w, w->r.y + w->r.h - y);
    gfx_fill(s, left, UI_PAPER);
    for (i = first; i < n && top + i < nlines; i++) {
        int a = line[top + i];
        gfx_text_on(s, f, x, w->r.y + PAD + i * line_h(), text + a, line_end(a, &next) - a, UI_FG, UI_PAPER);
    }
    w->drawn = left;
    changed = nlines;
}

static void mouse(struct widget *w, const struct mouse *m)
{
    (void)w;
    if (m->kind == M_WHEEL) scroll_to(top - 3 * m->wheel);
}

static void describe(struct widget *w, struct text *out)
{
    int i, next;
    text_printf(out, "  story %d %d %d %d\n", w->r.x, w->r.y, w->r.w, w->r.h);
    for (i = 0; i < rows() && top + i < nlines; i++) {
        int a = line[top + i], n = line_end(a, &next) - a;
        if (n) text_printf(out, "  line \"%.*s\" %d %d %d %d\n", n, text + a, w->r.x + PAD, w->r.y + PAD + i * line_h(), w->r.w - 2 * PAD, line_h());
    }
}

/* ---- the writer ---- */

static void say(const char *what)
{
    char b[120];
    snprintf(b, sizeof b, "%s (seed %u)", what, seed);
    label_set(state, b);
}

static void show_buttons(void)
{
    struct widget *on = child ? &stop_it->w : &write_it->w, *off = child ? &write_it->w : &stop_it->w;
    int focused = win->focus == off;
    widget_show(off, 0);
    widget_show(on, 1);
    if (focused) widget_focus(on);
}

/* After this no llm of ours runs; returns its status, 0 if there was none. */
static int end_child(int kill_it)
{
    int status = 0;
    if (!child) return 0;
    ui_watch(from_child, 0, NULL, NULL);
    close(from_child);
    if (kill_it) kill(child, SIGKILL);
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}     /* ECHILD: the loop was faster */
    child = 0;
    return status;
}

static void child_wrote(int fd, int revents, void *data)
{
    char b[1024];
    long n = (long)read(fd, b, sizeof b);

    (void)revents;
    (void)data;
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (n > 0) {
        add(b, (int)n);
        return;
    }
    if (end_child(0)) label_set(state, "There is no story: the language model did not work.");
    else say("Written");
    show_buttons();
}

static void run_llm(int out)           /* in the child */
{
    char number[16], b[200], *prompt = begin->s;
    int sig, null = open("/dev/null", O_RDONLY);

    for (sig = 1; sig < 32; sig++) signal(sig, SIG_DFL);    /* SIGPIPE ends it if this window dies */
    if (null >= 0) dup2(null, 0);
    dup2(out, 1);
    dup2(out, 2);                       /* its complaints are sentences, for the page */
    if (*prompt == '-') {               /* not an option */
        prompt = malloc((size_t)begin->len + 2);
        if (!prompt) _exit(1);
        *prompt = ' ';
        strcpy(prompt + 1, begin->s);
    }
    snprintf(number, sizeof number, "%u", seed);
    execlp("llm", "llm", "-seed", number, prompt, (char *)NULL);
    snprintf(b, sizeof b, "The language model, llm, is not installed here: %s.\n", strerror(errno));
    if (write(1, b, strlen(b)) < 0) _exit(126);
    _exit(127);
}

static void start(void)
{
    int fds[2];

    end_child(1);
    len = 0;
    wrap(0);
    if (pipe(fds) < 0) {
        label_set(state, strerror(errno));
        show_buttons();
        return;
    }
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    child = fork();
    if (child == 0) run_llm(fds[1]);
    close(fds[1]);
    if (child < 0) {
        child = 0;
        label_set(state, strerror(errno));
        close(fds[0]);
    } else {
        from_child = fds[0];
        ui_watch(from_child, POLLIN, child_wrote, NULL);
        say("Writing...");
    }
    show_buttons();
}

static void write_clicked(void *arg)
{
    (void)arg;
    start();
}

static void stop_clicked(void *arg)
{
    (void)arg;
    end_child(1);
    say("Stopped");
    show_buttons();
}

static void another_clicked(void *arg)
{
    (void)arg;
    seed++;
    start();
}

static void entered(struct field *f)
{
    (void)f;
    start();
}

/* ---- the window ---- */

static int key(struct window *w, const struct key *k)
{
    (void)w;
    if (k->usage == K_PGUP) scroll_to(top - rows() + 1);
    else if (k->usage == K_PGDN) scroll_to(top + rows() - 1);
    else return 0;
    return 1;
}

static void layout(struct window *w)
{
    int y = 72;
    question->w.r = rect_make(12, 8, w->w - 24, 24);
    begin->w.r = rect_make(12, 34, w->w - 12 - 208, 28);
    write_it->w.r = stop_it->w.r = rect_make(w->w - 200, 34, 80, 28);
    another->w.r = rect_make(w->w - 112, 34, 100, 28);
    page.r = rect_make(0, y, w->w - SCROLLBAR_W, w->h - y - 28);
    bar->w.r = rect_make(w->w - SCROLLBAR_W, y, SCROLLBAR_W, w->h - y - 28);
    state->w.r = rect_make(12, w->h - 26, w->w - 24, 24);
    wrap(0);
}

int main(int argc, char **argv)
{
    struct text beginning = { NULL, 0, 0 };
    int i = 1;

    seed = (unsigned)time(NULL) % 100000u;
    if (argc > 1 && !strcmp(argv[1], "-seed")) {
        if (argc < 3) {
            fprintf(stderr, "usage: stories [-seed N] [HOW IT BEGINS...]\n");
            return 2;
        }
        seed = (unsigned)strtoul(argv[2], NULL, 10);
        i = 3;
    }
    for (; i < argc; i++) text_printf(&beginning, "%s%s", beginning.len ? " " : "", argv[i]);

    ui_min_size(420, 220);
    win = ui_window("Stories", 620, 440, 0);
    question = ui_label(win, "How does the story begin?");
    begin = ui_field(win, entered);
    field_set(begin, beginning.len ? beginning.s : BEGINNING);
    write_it = ui_button(win, "Write", write_clicked, NULL);
    stop_it = ui_button(win, "Stop", stop_clicked, NULL);
    another = ui_button(win, "Another one", another_clicked, NULL);
    page.draw = draw;
    page.mouse = mouse;
    page.describe = describe;
    widget_add(win, &page);
    bar = ui_scrollbar(win, bar_moved);
    state = ui_label(win, "A small language model writes it, inside this computer.");
    state->fg = UI_DIM;
    win->layout = layout;
    win->key = key;
    widget_show(&stop_it->w, 0);
    widget_focus(&begin->w);
    i = ui_run();
    end_child(1);                       /* also when the desktop has gone */
    return i;
}
