/* Interactive line editing on a raw terminal: movement, history, completion. */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include "sh.h"

#define HIST_MAX 500

static char *hist[HIST_MAX];
static int nhist;

void history_add(const char *line)
{
    if (!*line || (nhist && !strcmp(hist[nhist - 1], line)))
        return;
    if (nhist == HIST_MAX) {
        free(hist[0]);
        memmove(hist, hist + 1, (HIST_MAX - 1) * sizeof *hist);
        nhist--;
    }
    hist[nhist++] = xstrdup(line);
}

void history_load(const char *path)
{
    FILE *f = fopen(path, "r");
    struct buf b = { NULL, 0, 0 };

    if (!f)
        return;
    while (read_line(f, &b, NULL))
        history_add(buf_str(&b));
    fclose(f);
    buf_free(&b);
}

void history_save(const char *path)
{
    FILE *f;
    int i;

    if (!nhist)
        return;
    f = fopen(path, "w");
    if (!f)
        return;
    for (i = 0; i < nhist; i++)
        fprintf(f, "%s\n", hist[i]);
    fclose(f);
}

void history_print(void)
{
    int i;
    for (i = 0; i < nhist; i++)
        printf("%5d  %s\n", i + 1, hist[i]);
}

struct editor {
    const char *prompt;         /* last line of the prompt */
    size_t plen, cols;
    struct buf line;
    size_t pos;
};

static void out(const char *s, size_t n) { write_all(1, s, n); }

/* ---- UTF-8: a character may be several bytes, and takes one column ---- */

static int inner(char c) { return ((unsigned char)c & 0xc0) == 0x80; }  /* any byte but the first */

static size_t columns(const char *s, size_t n)
{
    size_t i, c = 0;
    for (i = 0; i < n; i++)
        c += !inner(s[i]);
    return c;
}

static size_t before(const struct editor *e, size_t at)
{
    if (at)
        do at--; while (at && inner(e->line.p[at]));
    return at;
}

static size_t after(const struct editor *e, size_t at)
{
    if (at < e->line.n)
        do at++; while (at < e->line.n && inner(e->line.p[at]));
    return at;
}

/* Redraws the line. Long lines scroll sideways, so they never wrap. */
static void refresh(struct editor *e)
{
    struct buf o = { NULL, 0, 0 };
    size_t width = columns(e->prompt, e->plen), room = e->cols > width + 8 ? e->cols - width - 1 : 8;
    size_t from = 0, end, i, skip = columns(e->line.p, e->pos);
    char seq[32];

    for (; skip > room; skip--)
        from = after(e, from);
    for (end = from, i = 0; i < room && end < e->line.n; i++)
        end = after(e, end);
    buf_addc(&o, '\r');
    buf_add(&o, e->prompt, e->plen);
    for (i = from; i < end; i++) {
        unsigned char c = (unsigned char)e->line.p[i];
        buf_addc(&o, c < 32 || c == 127 ? '?' : c);
    }
    buf_puts(&o, "\033[K");
    if (end > e->pos) {
        sprintf(seq, "\033[%luD", (unsigned long)columns(e->line.p + e->pos, end - e->pos));
        buf_puts(&o, seq);
    }
    out(o.p, o.n);
    buf_free(&o);
}

/* Is the character left of the cursor complete? What is not UTF-8 counts as complete. */
static int whole(const struct editor *e)
{
    size_t at = before(e, e->pos);
    unsigned char c = (unsigned char)e->line.p[at];
    return e->pos - at >= (c >= 0xf0 ? 4u : c >= 0xe0 ? 3u : c >= 0xc0 ? 2u : 1u);
}

static void set_line(struct editor *e, const char *s)
{
    e->line.n = 0;
    buf_puts(&e->line, s);
    e->pos = e->line.n;
}

static void insert(struct editor *e, const char *s, size_t n)
{
    size_t tail = e->line.n - e->pos;
    buf_add(&e->line, s, n);                /* grows the buffer */
    memmove(e->line.p + e->pos + n, e->line.p + e->pos, tail);
    memcpy(e->line.p + e->pos, s, n);
    e->pos += n;
}

static void erase(struct editor *e, size_t from, size_t to)
{
    memmove(e->line.p + from, e->line.p + to, e->line.n - to + 1);
    e->line.n -= to - from;
    e->pos = from;
}

/* ---- completion ---- */

static int word_break(int c) { return c && strchr(" \t;|&<>()", c); }

static void add_match(struct vec *m, const char *prefix, const char *name)
{
    if (!strncmp(name, prefix, strlen(prefix)))
        vec_add(m, xstrdup(name));
}

static void complete_commands(const char *prefix, struct vec *m)
{
    const char *path = var_get("PATH"), *name;
    struct func *f;
    int i;

    for (i = 0; (name = builtin_name(i)) != NULL; i++)
        add_match(m, prefix, name);
    for (i = 0; (name = alias_name(i)) != NULL; i++)
        add_match(m, prefix, name);
    for (f = functions; f; f = f->next)
        add_match(m, prefix, f->name);
    while (path && *path) {
        const char *end = strchr(path, ':');
        char *dir = xstrndup(path, end ? (size_t)(end - path) : strlen(path));
        DIR *d = opendir(*dir ? dir : ".");
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL)
                if (de->d_name[0] != '.')
                    add_match(m, prefix, de->d_name);
            closedir(d);
        }
        free(dir);
        path = end ? end + 1 : "";
    }
}

/* Names in the directory part of word that start with its last component.
 * Directories get a '/' appended. */
static void complete_paths(const char *word, struct vec *m, int programs_only)
{
    const char *slash = strrchr(word, '/');
    const char *base = slash ? slash + 1 : word;
    char *dir = slash ? xstrndup(word, (size_t)(slash - word + 1)) : xstrdup("");
    char *open_dir = xstrdup(*dir ? dir : ".");
    DIR *d;

    if (dir[0] == '~' && dir[1] == '/' && var_get("HOME")) {
        free(open_dir);
        open_dir = path_join(var_get("HOME"), dir + 2);
    }
    d = opendir(open_dir);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            char *full;
            struct stat st;
            int isdir, exec;
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") ||
                (de->d_name[0] == '.' && base[0] != '.') ||
                strncmp(de->d_name, base, strlen(base)))
                continue;
            full = path_join(open_dir, de->d_name);
            isdir = !stat(full, &st) && S_ISDIR(st.st_mode);
            exec = !isdir && !stat(full, &st) && (st.st_mode & 0111);
            free(full);
            if (!programs_only || isdir || exec) {
                struct buf b = { NULL, 0, 0 };
                buf_puts(&b, dir);
                buf_puts(&b, de->d_name);
                if (isdir)
                    buf_addc(&b, '/');
                vec_add(m, xstrdup(buf_str(&b)));
                buf_free(&b);
            }
        }
        closedir(d);
    }
    free(dir);
    free(open_dir);
}

static void list_matches(const struct vec *m, size_t cols)
{
    size_t width = 0, per, i;

    for (i = 0; i < (size_t)m->n; i++)
        if (columns(path_base(m->v[i]), strlen(path_base(m->v[i]))) > width)
            width = columns(path_base(m->v[i]), strlen(path_base(m->v[i])));
    width += 2;
    per = cols / width ? cols / width : 1;
    out("\n", 1);
    for (i = 0; i < (size_t)m->n; i++) {
        const char *name = path_base(m->v[i]);
        size_t k;
        out(name, strlen(name));
        if (i + 1 == (size_t)m->n || (i + 1) % per == 0)
            out("\n", 1);
        else
            for (k = columns(name, strlen(name)); k < width; k++)
                out(" ", 1);
    }
}

static void complete(struct editor *e, int again)
{
    size_t start = e->pos, i, common, plen, k;
    struct vec m = { NULL, 0, 0 };
    char *raw, *word, *w;
    int command;

    while (start > 0 && !word_break((unsigned char)e->line.p[start - 1]))
        start--;
    for (i = start; i > 0 && (e->line.p[i - 1] == ' ' || e->line.p[i - 1] == '\t'); i--)
        ;
    command = i == 0 || strchr(";|&(", e->line.p[i - 1]) != NULL;
    raw = xstrndup(e->line.p + start, e->pos - start);
    word = xstrdup(raw);
    for (w = word, k = 0; raw[k]; k++) {        /* drop quoting */
        if (raw[k] == '\\' && raw[k + 1])
            k++;
        else if (raw[k] == '\'' || raw[k] == '"')
            continue;
        *w++ = raw[k];
    }
    *w = 0;
    if (command && !strchr(word, '/'))
        complete_commands(word, &m);
    else
        complete_paths(word, &m, command);
    vec_sort(&m);
    for (i = 1, k = 1; i < (size_t)m.n; i++) {     /* unique */
        if (strcmp(m.v[i], m.v[k - 1]))
            m.v[k++] = m.v[i];
        else
            free(m.v[i]);
    }
    if (m.n)
        m.v[m.n = (int)k] = NULL;
    if (!m.n) {
        out("\a", 1);
        goto done;
    }
    common = strlen(m.v[0]);
    for (i = 1; i < (size_t)m.n; i++)
        for (k = 0; k < common; k++)
            if (m.v[i][k] != m.v[0][k]) {
                common = k;
                break;
            }
    while (common && inner(m.v[0][common]))
        common--;                               /* only whole characters */
    plen = strlen(word);
    if (common > plen) {
        for (k = plen; k < common; k++) {
            if (strchr(" \t;|&<>()'\"\\$*?[`#", m.v[0][k]))
                insert(e, "\\", 1);
            insert(e, m.v[0] + k, 1);
        }
    }
    if (m.n == 1) {
        if (!common || m.v[0][common - 1] != '/')
            insert(e, " ", 1);
    } else if (common <= plen) {
        if (again)
            list_matches(&m, e->cols);
        else
            out("\a", 1);
    }
done:
    free(raw);
    free(word);
    vec_free(&m);
}

/* ---- the editor ---- */

static int read_key(void)
{
    unsigned char c;
    for (;;) {
        ssize_t r = read(0, &c, 1);
        if (r == 1)
            return c;
        if (r == 0 || errno != EINTR)
            return -1;
        run_pending_traps();
    }
}

enum { K_UP = 256, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_DEL, K_NONE };

static int escape_key(void)
{
    int c = read_key(), n = 0;

    if (c != '[' && c != 'O')
        return K_NONE;
    c = read_key();
    while (c >= '0' && c <= '9') {
        n = n * 10 + c - '0';
        c = read_key();
    }
    while (c == ';' || (c >= '0' && c <= '9'))
        c = read_key();
    switch (c) {
    case 'A': return K_UP;
    case 'B': return K_DOWN;
    case 'C': return K_RIGHT;
    case 'D': return K_LEFT;
    case 'H': return K_HOME;
    case 'F': return K_END;
    case '~':
        return n == 3 ? K_DEL : n == 1 || n == 7 ? K_HOME : n == 4 || n == 8 ? K_END : K_NONE;
    default:
        return K_NONE;
    }
}

char *edit_line(const char *prompt, int *interrupted)
{
    struct editor e;
    struct termios cooked, raw;
    struct winsize ws;
    const char *last;
    int c, at, tabs = 0, eof = 0;
    char *saved = NULL, *result;

    *interrupted = 0;
    memset(&e, 0, sizeof e);
    buf_str(&e.line);
    last = strrchr(prompt, '\n');
    if (last) {
        out(prompt, (size_t)(last + 1 - prompt));
        prompt = last + 1;
    }
    e.prompt = prompt;
    e.plen = strlen(prompt);
    e.cols = ioctl(0, TIOCGWINSZ, &ws) == 0 && ws.ws_col ? ws.ws_col : 80;
    if (tcgetattr(0, &cooked)) {
        buf_free(&e.line);
        return NULL;
    }
    raw = cooked;
    raw.c_lflag &= ~(tcflag_t)(ICANON | ECHO | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(0, TCSADRAIN, &raw);
    at = nhist;
    out(e.prompt, e.plen);
    for (;;) {
        int plain_append;
        c = read_key();
        if (c == 27)
            c = escape_key();
        if (c != '\t')
            tabs = 0;
        if (c < 0) {
            eof = e.line.n == 0;
            break;
        }
        if (c == '\r' || c == '\n') {
            e.pos = e.line.n;
            refresh(&e);
            break;
        }
        plain_append = 0;
        switch (c) {
        case 1: case K_HOME: e.pos = 0; break;
        case 5: case K_END: e.pos = e.line.n; break;
        case 2: case K_LEFT: e.pos = before(&e, e.pos); break;
        case 6: case K_RIGHT: e.pos = after(&e, e.pos); break;
        case 3:
            out("^C", 2);
            *interrupted = 1;
            e.line.n = 0;
            e.line.p[0] = 0;
            goto finish;
        case 4:
            if (!e.line.n) {
                eof = 1;
                goto finish;
            }
            /* fall through */
        case K_DEL:
            if (e.pos < e.line.n)
                erase(&e, e.pos, after(&e, e.pos));
            break;
        case 8: case 127:
            if (e.pos)
                erase(&e, before(&e, e.pos), e.pos);
            break;
        case 11: erase(&e, e.pos, e.line.n); break;            /* ^K */
        case 21: erase(&e, 0, e.pos); break;                   /* ^U */
        case 23: {                                             /* ^W */
            size_t from = e.pos;
            while (from && e.line.p[from - 1] == ' ')
                from--;
            while (from && e.line.p[from - 1] != ' ')
                from--;
            erase(&e, from, e.pos);
            break;
        }
        case 12: out("\033[H\033[2J", 7); break;               /* ^L */
        case 16: case K_UP:
            if (at > 0) {
                if (at == nhist) {
                    free(saved);
                    saved = xstrdup(e.line.p);
                }
                set_line(&e, hist[--at]);
            }
            break;
        case 14: case K_DOWN:
            if (at < nhist) {
                at++;
                set_line(&e, at == nhist ? (saved ? saved : "") : hist[at]);
            }
            break;
        case '\t':
            complete(&e, tabs++);
            break;
        default:
            if (c >= 32 && c < 256) {
                char ch = (char)c;
                plain_append = e.pos == e.line.n && e.plen + e.line.n + 2 < e.cols;
                insert(&e, &ch, 1);
                if (plain_append)
                    out(&ch, 1);
                else
                    plain_append = !whole(&e);          /* draw when the rest has come */
            }
            break;
        }
        if (!plain_append)
            refresh(&e);
    }
finish:
    out("\n", 1);
    tcsetattr(0, TCSADRAIN, &cooked);
    free(saved);
    result = eof ? NULL : xstrdup(e.line.p);
    buf_free(&e.line);
    return result;
}
