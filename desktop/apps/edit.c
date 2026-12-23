/* edit [FILE]: the text editor in a terminal, or on the console. Same keys as in the window. */
#include "../lib/doc.h"
#include "../lib/gfx.h"
#include "../lib/keymap.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#define MAX_COLS 300

static struct doc *doc;
static struct termios before;
static int rows, cols, top, left;       /* rows of text; two more hold the status and the help */
static struct text out;
static struct text *shown;              /* what each row of the terminal has now */
static int nshown;
static char note[300], needle[100];
static struct text clip;
static volatile sig_atomic_t resized, hung_up;
static int given_up;                    /* the user does not want the changes */

static void on_winch(int sig)
{
    (void)sig;
    resized = 1;
}

static void on_hangup(int sig)
{
    (void)sig;
    hung_up = 1;
}

static void rescue(void)
{
    if (!given_up) doc_rescue(doc);
}

static void restore(void)
{
    fputs("\033[0m\033[?1049l\033[?25h", stdout);
    fflush(stdout);
    tcsetattr(0, TCSANOW, &before);
}

static void measure(void)
{
    struct winsize ws;
    int i;
    if (ioctl(1, TIOCGWINSZ, &ws) < 0 || !ws.ws_col || !ws.ws_row) ws.ws_col = 80, ws.ws_row = 24;
    cols = ws.ws_col > MAX_COLS ? MAX_COLS : ws.ws_col;
    rows = ws.ws_row > 3 ? ws.ws_row - 2 : 1;
    for (i = 0; i < nshown; i++) text_free(&shown[i]);
    free(shown);
    nshown = rows + 2;
    shown = calloc((size_t)nshown, sizeof *shown);
    if (!shown) exit(1);
    text_add(&out, "\033[0m\033[2J", -1);
}

/* Sends a row if it is not already there. */
static void row_is(int row, struct text *line)
{
    if (!shown[row].s || strcmp(shown[row].s, line->s)) {
        text_printf(&out, "\033[%d;1H", row + 1);
        text_add(&out, line->s, line->len);
        text_add(&out, "\033[0m\033[K", -1);
        shown[row].len = 0;
        text_add(&shown[row], line->s, line->len);
    }
}

static void put_all(void)
{
    int at = 0;
    while (at < out.len) {
        long n = (long)write(1, out.s + at, (size_t)(out.len - at));
        if (n < 0 && (errno != EINTR || hung_up)) exit(1);
        if (n > 0) at += (int)n;
    }
    out.len = 0;
}

static int letters(const char *s)
{
    int n = 0;
    for (; *s; s++) n += (*s & 0xc0) != 0x80;
    return n;
}

/* question: NULL, or what is asked in the status line, with the answer so far */
static void paint(const char *question, const char *answer)
{
    static const char *const kinds[T_COUNT] = { "0", "0;1;35", "0;36", "0;33", "0;32", "0;2", "0;34" };
    static struct doc_cell c[MAX_COLS];
    struct text line = { NULL, 0, 0 };
    int i, x, n, at_line, at_col, digits = 3, width;
    char b[4];

    for (i = buf_lines(doc->b); i >= 1000; i /= 10) digits++;
    width = cols - digits - 1;
    if (width < 1) width = 1;
    doc_where(doc, doc->at, &at_line, &at_col);
    if (at_line < top) top = at_line;
    if (at_line >= top + rows) top = at_line - rows + 1;
    if (at_col < left) left = at_col > 8 ? at_col - 8 : 0;
    if (at_col >= left + width) left = at_col - width + 9;
    text_add(&out, "\033[?25l", -1);
    for (i = 0; i < rows; i++) {
        int kind = -1;
        line.len = 0;
        if (top + i < buf_lines(doc->b)) text_printf(&line, "\033[2m%*d\033[0m ", digits, top + i + 1);
        else text_add(&line, "\033[2m~\033[0m", -1);
        n = doc_cells(doc, top + i, left, c, width);
        for (x = 0; x < n; x++) {
            int k = c[x].kind | c[x].selected << 7;
            if (k != kind) text_printf(&line, "\033[%s%sm", kinds[c[x].kind], c[x].selected ? ";7" : "");
            kind = k;
            text_add(&line, b, utf8_put(b, c[x].ch));
        }
        row_is(i, &line);
    }
    line.len = 0;
    if (question) {
        text_printf(&line, "\033[7m%s %s", question, answer);
    } else {
        text_printf(&line, "\033[7m%s%.100s  %d:%d  %s", doc_modified(doc) ? "* " : "  ", *doc->path ? doc->path : "Unnamed",
                    at_line + 1, at_col + 1, note);
    }
    row_is(rows, &line);
    line.len = 0;
    text_add(&line, question ? "Enter accept   Esc cancel" : "^S save  ^Q quit  ^F find  F3 next  ^G line  ^Z undo  ^Y redo  ^X cut  ^C copy  ^V paste", cols < 86 && !question ? cols - 1 : -1);
    row_is(rows + 1, &line);
    if (question) text_printf(&out, "\033[%d;%dH", rows + 1, (int)strlen(question) + 2 + letters(answer));
    else text_printf(&out, "\033[%d;%dH", at_line - top + 1, digits + 2 + at_col - left);
    text_add(&out, "\033[?25h", -1);
    put_all();
    text_free(&line);
}

/* ---- keys: from escape sequences to what the window gets ---- */

static int byte(int wait)               /* -1: none, -2: interrupted, by a new size */
{
    unsigned char c;
    struct pollfd p;
    long n;
    if (hung_up) exit(1);
    p.fd = 0;
    p.events = POLLIN;
    if (wait >= 0 && poll(&p, 1, wait) <= 0) return -1;
    n = (long)read(0, &c, 1);
    if (n == 1) return c;
    if (n < 0 && errno == EINTR && !hung_up) return -2;
    exit(1);                            /* the terminal is gone */
    return -1;
}

static int read_key(unsigned *ch, int *mods)    /* returns the usage */
{
    static const char finals[] = "ABCDHF";
    static const short usages[] = { K_UP, K_DOWN, K_RIGHT, K_LEFT, K_HOME, K_END };
    int c = byte(-1), n = 0, p[2] = { 0, 0 }, i = 0;
    char u[4];
    const char *f;

    *ch = 0;
    *mods = 0;
    if (c == -2) return 0;
    if (c == 27) {
        c = byte(50);
        if (c < 0) return K_ESC;
        if (c != '[' && c != 'O') return 0;
        while ((c = byte(50)) >= 0 && c < '@') {
            if (c == ';') i = 1;
            else if (c >= '0' && c <= '9') p[i] = p[i] * 10 + c - '0';
        }
        if (p[1] > 1) *mods = ((p[1] - 1) & 1 ? MOD_SHIFT : 0) | ((p[1] - 1) & 4 ? MOD_CTRL : 0);
        if (c == 'Z') {
            *mods = MOD_SHIFT;
            *ch = '\t';
            return K_TAB;
        }
        if (c == 'R' || (c == '~' && p[0] == 13)) return K_F3;
        if (c > 0 && (f = strchr(finals, c)) != NULL) return usages[f - finals];
        if (c == '~') return p[0] == 3 ? K_DELETE : p[0] == 5 ? K_PGUP : p[0] == 6 ? K_PGDN : p[0] == 1 ? K_HOME : p[0] == 4 ? K_END : 0;
        return 0;
    }
    if (c == '\r' || c == '\n') {
        *ch = '\n';
        return K_ENTER;
    }
    if (c == 127 || c == 8) return K_BACKSPACE;
    if (c == '\t') {
        *ch = '\t';
        return K_TAB;
    }
    if (c < 32) {
        *mods = MOD_CTRL;
        *ch = (unsigned)(c + 'a' - 1);
        return 0;
    }
    u[n++] = (char)c;
    if (c >= 0xc0) {
        int need = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
        while (n < need && (c = byte(50)) >= 0) u[n++] = (char)c;
    }
    *ch = utf8_next(u, n, &i);
    return 0;
}

/* Asks for a text in the status line; 0 if cancelled. */
static int ask(const char *question, char *answer, int size)
{
    for (;;) {
        unsigned ch;
        int mods, usage, n = (int)strlen(answer);
        paint(question, answer);
        usage = read_key(&ch, &mods);
        if (resized) resized = 0, measure();
        if (usage == K_ESC || (ch == 'q' && mods)) return 0;
        if (usage == K_ENTER) return 1;
        if (usage == K_BACKSPACE) answer[utf8_prev(answer, n)] = 0;
        else if (ch == 'u' && mods) *answer = 0;
        else if (ch >= ' ' && !mods && n + 5 < size) answer[n + utf8_put(answer + n, ch)] = 0;
    }
}

static int save(void)
{
    char path[256];
    snprintf(path, sizeof path, "%s", doc->path);
    if (!*path) {
        if (!ask("Save as:", path, (int)sizeof path) || !*path) return 0;
        doc_set_path(doc, path);
    }
    if (doc_replaced(doc)) {
        char answer[8] = "";
        if (!ask("The file on the disk is another one now. Replace it (y or n)?", answer, (int)sizeof answer) || *answer != 'y') {
            strcpy(note, "Not saved");
            return 0;
        }
    }
    if (doc_save(doc) < 0) {
        snprintf(note, sizeof note, "Not saved: %s", strerror(errno));
        return 0;
    }
    snprintf(note, sizeof note, "Saved");
    return 1;
}

static int may_quit(void)
{
    char answer[8] = "";
    if (!doc_modified(doc)) return 1;
    if (!ask("Save the changes (y or n)?", answer, (int)sizeof answer)) return 0;
    return *answer == 'n' || (*answer == 'y' && save());
}

static void copy(int cut)
{
    int from, to;
    doc_selection(doc, &from, &to);
    if (from == to) return;
    clip.len = 0;
    doc_get(doc, from, to, &clip);
    if (cut) doc_insert(doc, "", 0);
}

static void find(int back)
{
    if (*needle && !doc_find(doc, needle, back)) snprintf(note, sizeof note, "Not found: %s", needle);
}

int main(int argc, char **argv)
{
    struct termios raw;
    struct sigaction sa;
    char number[16];

    if (argc > 2 || (argc == 2 && !strcmp(argv[1], "--help"))) {
        fprintf(stderr, "usage: edit [FILE]\n");
        return 2;
    }
    if (tcgetattr(0, &before) < 0 || !isatty(1)) {
        fprintf(stderr, "edit: needs a terminal\n");
        return 1;
    }
    doc = doc_new();
    if (argc == 2) {
        int r = doc_load(doc, argv[1]);
        if (r < 0) {
            fprintf(stderr, "edit: %s: %s\n", argv[1], strerror(errno));
            return 1;
        }
        if (r) strcpy(note, "New file");
        if (doc_rescued(doc)) strcpy(note, "There is a text that was not saved, in this name with .rescue~");
    }
    raw = before;
#ifdef ICRNL                            /* our terminals have no input flags: raw is raw */
    raw.c_iflag &= (tcflag_t)~(ICRNL | IXON);
#endif
    raw.c_lflag &= (tcflag_t)~(ICANON | ECHO | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(0, TCSANOW, &raw);
    atexit(restore);
    atexit(rescue);
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_winch;           /* without SA_RESTART: read returns */
    sigaction(SIGWINCH, &sa, NULL);
    sa.sa_handler = on_hangup;
    sigaction(SIGHUP, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    text_add(&out, "\033[?1049h", -1);
    measure();
    for (;;) {
        unsigned ch;
        int mods, usage;
        paint(NULL, NULL);
        usage = read_key(&ch, &mods);
        if (resized) {
            resized = 0;
            measure();
            continue;
        }
        *note = 0;
        if (usage == K_F3) {
            find(mods & MOD_SHIFT);
        } else if ((mods & MOD_CTRL) && ch && strchr("sqfgxcv", (int)ch)) {
            switch (ch) {
            case 's': save(); break;
            case 'q':
                if (!may_quit()) break;
                given_up = 1;
                return 0;
            case 'f': if (ask("Find:", needle, (int)sizeof needle)) find(0); break;
            case 'g':
                *number = 0;
                if (ask("Line:", number, (int)sizeof number)) doc_move(doc, buf_line_start(doc->b, atoi(number) - 1), 0);
                break;
            case 'v': if (clip.len) doc_insert(doc, clip.s, clip.len); break;
            default: copy(ch == 'x'); break;
            }
        } else {
            doc_key(doc, usage, ch, mods, rows - 1);
        }
    }
}
