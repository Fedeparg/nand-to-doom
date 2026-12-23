#include "doc.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "gfx.h"
#include "keymap.h"

#define TAB 8

static void *grow(void *p, int *cap, int need, size_t size)
{
    int n = *cap ? *cap : 64;
    if (need <= *cap) return p;
    while (n < need) n *= 2;
    p = realloc(p, (size_t)n * size);
    if (!p) {
        fprintf(stderr, "out of memory\n");
        exit(1);
    }
    *cap = n;
    return p;
}

struct doc *doc_new(void)
{
    struct doc *d = calloc(1, sizeof *d);
    if (!d) {
        fprintf(stderr, "out of memory\n");
        exit(1);
    }
    d->b = buf_new();
    d->goal = -1;
    d->state = grow(NULL, &d->state_cap, 1, 1);
    d->state[0] = 0;
    return d;
}

static void forget_undo(struct doc *d, int from)
{
    while (d->nundo > from) free(d->undo[--d->nundo].s);
}

void doc_free(struct doc *d)
{
    forget_undo(d, 0);
    buf_free(d->b);
    free(d->undo);
    free(d->state);
    free(d->line);
    free(d->kinds);
    free(d);
}

/* ---- colours ---- */

static int is_word(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 128; }

static int among(const char *const *list, const char *s, int n)
{
    for (; *list; list++)
        if (!strncmp(*list, s, (size_t)n) && !(*list)[n]) return 1;
    return 0;
}

/* Fills kinds (one per byte) and returns the state at the start of the next line.
 * State: 0, 1 inside a comment, 2 in a directive that goes on */
static int colour(int lang, int state, const char *s, int n, unsigned char *kinds)
{
    static const char *const c_words[] = {
        "break", "case", "continue", "default", "do", "else", "for", "goto", "if", "return", "sizeof", "switch", "while", NULL
    };
    static const char *const c_types[] = {
        "auto", "char", "const", "double", "enum", "extern", "float", "inline", "int", "long", "register", "restrict", "short",
        "signed", "static", "struct", "typedef", "union", "unsigned", "void", "volatile", "FILE", "NULL", "size_t",
        "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "ssize_t", "va_list", NULL
    };
    static const char *const sh_words[] = {
        "if", "then", "else", "elif", "fi", "for", "in", "do", "done", "while", "until", "case", "esac", "return", "exit",
        "break", "continue", "local", "export", "set", "shift", "cd", NULL
    };
    int i = 0, k, directive = state == 2, comment = state == 1, start = 1;

    if (lang == LANG_NONE) {
        memset(kinds, T_PLAIN, (size_t)n);
        return 0;
    }
    while (i < n) {
        int c = (unsigned char)s[i], from = i, kind = directive ? T_DIRECTIVE : T_PLAIN;
        if (comment) {
            while (i < n && !(s[i] == '*' && i + 1 < n && s[i + 1] == '/')) i++;
            if (i < n) i += 2, comment = 0;
            kind = T_COMMENT;
        } else if (lang == LANG_C && c == '/' && i + 1 < n && s[i + 1] == '*') {
            comment = 1;
            i += 2;
            kind = T_COMMENT;
        } else if (lang == LANG_C && c == '/' && i + 1 < n && s[i + 1] == '/') {
            i = n;
            kind = T_COMMENT;
        } else if (lang == LANG_SCRIPT && c == '#' && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t')) {
            i = n;
            kind = T_COMMENT;
        } else if (lang == LANG_C && c == '#' && start) {
            directive = 1;
            kind = T_DIRECTIVE;
            i++;
        } else if (c == '"' || c == '\'') {
            for (i++; i < n && s[i] != c; i++)
                if (s[i] == '\\' && i + 1 < n && !(lang == LANG_SCRIPT && c == '\'')) i++;
            if (i < n) i++;
            kind = T_STRING;
        } else if (c >= '0' && c <= '9') {
            while (i < n && (is_word((unsigned char)s[i]) || s[i] == '.')) i++;
            if (!directive) kind = T_NUMBER;
        } else if (is_word(c)) {
            while (i < n && is_word((unsigned char)s[i])) i++;
            if (directive) kind = T_DIRECTIVE;
            else if (among(lang == LANG_C ? c_words : sh_words, s + from, i - from)) kind = T_KEYWORD;
            else if (lang == LANG_C && among(c_types, s + from, i - from)) kind = T_TYPE;
        } else {
            i++;
        }
        if (c != ' ' && c != '\t') start = 0;
        for (k = from; k < i; k++) kinds[k] = (unsigned char)kind;
    }
    if (comment) return 1;
    return directive && n && s[n - 1] == '\\' ? 2 : 0;
}

/* Reads a line into the scratch space; returns its length. */
static int fetch(struct doc *d, int line, int *start)
{
    int n;
    *start = buf_line_start(d->b, line);
    n = buf_line_end(d->b, line) - *start;
    if (n + 1 > d->line_cap) {
        int cap = d->line_cap;
        d->line = grow(d->line, &d->line_cap, n + 1, 1);
        d->kinds = grow(d->kinds, &cap, n + 1, 1);
    }
    return buf_read(d->b, *start, d->line, n);
}

/* The states must be right up to this line. */
static void need_state(struct doc *d, int line)
{
    int start, n, s;
    if (d->lang == LANG_NONE) return;
    d->state = grow(d->state, &d->state_cap, buf_lines(d->b) + 1, 1);
    while (d->valid < line) {
        n = fetch(d, d->valid, &start);
        s = colour(d->lang, d->state[d->valid], d->line, n, d->kinds);
        d->valid++;
        if (d->valid <= d->known && d->state[d->valid] == s) {
            d->valid = d->known;        /* the edit changes nothing from here on */
            continue;
        }
        d->state[d->valid] = (unsigned char)s;
        if (d->known < d->valid) d->known = d->valid;
    }
}

/* An edit in a line has added (or, negative, removed) that many lines after it. The states of the
 * lines below stay as they were, with new numbers: right again if a scan arrives at one of them
 * with the same result. (Between valid and known they only agree with each other.) */
static void lines_changed(struct doc *d, int line, int delta)
{
    int last, from;

    if (d->lang == LANG_NONE) return;
    if (line > d->valid) {              /* what is known above it remains */
        if (d->known > line) d->known = line;
        return;
    }
    last = line < d->valid ? d->valid : d->known;
    d->valid = d->known = line;
    from = delta > 0 ? line + 1 : line + 1 - delta;     /* the first line that only moves */
    if (last < from) return;
    d->state = grow(d->state, &d->state_cap, last + delta + 2, 1);
    memmove(d->state + from + delta, d->state + from, (size_t)(last - from + 1));
    if (delta > 0) memset(d->state + line + 1, 255, (size_t)delta);     /* like no state */
    d->known = last + delta;
}

/* ---- changing the text ---- */

static struct undo *record(struct doc *d, int at, int n, int inserted)
{
    struct undo *u;
    forget_undo(d, d->done);
    if (d->saved > d->done) d->saved = -1;
    d->undo = grow(d->undo, &d->undo_cap, d->nundo + 1, sizeof *d->undo);
    u = &d->undo[d->nundo++];
    d->done = d->nundo;
    u->at = at;
    u->n = n;
    u->inserted = inserted;
    u->group = d->group;
    u->cap = 0;
    u->s = grow(NULL, &u->cap, n, 1);
    return u;
}

static void raw_insert(struct doc *d, int at, const char *s, int n)
{
    int line = buf_line_of(d->b, at), before = buf_lines(d->b);
    if (buf_insert(d->b, at, s, n) < 0) {
        fprintf(stderr, "out of memory\n");
        exit(1);
    }
    lines_changed(d, line, buf_lines(d->b) - before);
}

static void raw_delete(struct doc *d, int at, int n)
{
    int line = buf_line_of(d->b, at), before = buf_lines(d->b);
    buf_delete(d->b, at, n);
    lines_changed(d, line, buf_lines(d->b) - before);
}

static void insert(struct doc *d, int at, const char *s, int n, int typed)
{
    struct undo *u = d->done ? &d->undo[d->done - 1] : NULL;
    if (typed && d->typing && u && d->done == d->nundo && d->done != d->saved && u->inserted && u->at + u->n == at) {
        u->s = grow(u->s, &u->cap, u->n + n, 1);       /* goes on with the same word */
        memcpy(u->s + u->n, s, (size_t)n);
        u->n += n;
    } else {
        u = record(d, at, n, 1);
        memcpy(u->s, s, (size_t)n);
    }
    d->typing = typed;
    raw_insert(d, at, s, n);
}

static void delete(struct doc *d, int at, int n)
{
    struct undo *u;
    if (n <= 0) return;
    u = record(d, at, n, 0);
    buf_read(d->b, at, u->s, n);
    raw_delete(d, at, n);
    d->typing = 0;
}

void doc_selection(const struct doc *d, int *from, int *to)
{
    *from = d->at < d->mark ? d->at : d->mark;
    *to = d->at + d->mark - *from;
}

static void replace(struct doc *d, const char *s, int n, int typed)
{
    int from, to;
    doc_selection(d, &from, &to);
    if (from != to || !typed || !d->typing) d->group++;
    delete(d, from, to - from);
    if (n) insert(d, from, s, n, typed);
    d->at = d->mark = from + n;
    d->goal = -1;
}

void doc_insert(struct doc *d, const char *s, int n)
{
    replace(d, s, n, 0);
    d->typing = 0;
}

void doc_undo(struct doc *d)
{
    int group = d->done ? d->undo[d->done - 1].group : 0;
    d->typing = 0;
    while (d->done && d->undo[d->done - 1].group == group) {
        struct undo *u = &d->undo[--d->done];
        if (u->inserted) raw_delete(d, u->at, u->n);
        else raw_insert(d, u->at, u->s, u->n);
        d->at = u->inserted ? u->at : u->at + u->n;
        d->mark = d->at;
        d->goal = -1;
    }
}

void doc_redo(struct doc *d)
{
    int group = d->done < d->nundo ? d->undo[d->done].group : 0;
    d->typing = 0;
    while (d->done < d->nundo && d->undo[d->done].group == group) {
        struct undo *u = &d->undo[d->done++];
        if (u->inserted) raw_insert(d, u->at, u->s, u->n);
        else raw_delete(d, u->at, u->n);
        d->at = u->inserted ? u->at + u->n : u->at;
        d->mark = d->at;
        d->goal = -1;
    }
}

int doc_modified(const struct doc *d) { return d->done != d->saved; }

/* ---- files ---- */

int doc_set_path(struct doc *d, const char *path)
{
    static const char *const c[] = { "c", "h", "S", "s", "cc", "cpp", "rs", "js", "css", NULL };
    static const char *const script[] = { "sh", "mk", "py", "conf", "t", NULL };
    const char *name = strrchr(path, '/'), *dot;

    if (strlen(path) >= sizeof d->path) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (strcmp(path, d->path)) memset(&d->disk, 0, sizeof d->disk);
    strcpy(d->path, path);
    name = name ? name + 1 : path;
    dot = strrchr(name, '.');
    d->lang = LANG_NONE;
    if (dot && among(c, dot + 1, (int)strlen(dot + 1))) d->lang = LANG_C;
    else if ((dot && among(script, dot + 1, (int)strlen(dot + 1))) || !strcmp(name, "Makefile") || !strcmp(name, "rc") ||
             !strcmp(name, "profile"))
        d->lang = LANG_SCRIPT;
    d->valid = d->known = 0;
    return 0;
    d->state[0] = 0;
}

static void note_disk(struct doc *d, const struct stat *st)     /* NULL: no file */
{
    d->disk.exists = st != NULL;
    if (!st) return;
    d->disk.ino = (unsigned long)st->st_ino;
    d->disk.size = (unsigned long)st->st_size;
    d->disk.when = (long long)st->st_mtime;
}

int doc_replaced(const struct doc *d)
{
    struct stat st;
    if (stat(d->path, &st) < 0) return 0;
    return !d->disk.exists || d->disk.ino != (unsigned long)st.st_ino || d->disk.size != (unsigned long)st.st_size ||
           d->disk.when != (long long)st.st_mtime;
}

int doc_load(struct doc *d, const char *path)
{
    struct stat st;
    static char block[16384];
    struct buf *b;
    size_t n;
    int bad = 0;
    FILE *f;

    if (strlen(path) >= sizeof d->path) {
        errno = ENAMETOOLONG;
        return -1;
    }
    f = fopen(path, "rb");
    if (!f && errno != ENOENT) return -1;
    if (f && fstat(fileno(f), &st) < 0) memset(&st, 0, sizeof st);
    if (f && S_ISDIR(st.st_mode)) {
        fclose(f);
        errno = EISDIR;
        return -1;
    }
    b = buf_new();
    while (f && (n = fread(block, 1, sizeof block, f)) > 0)
        if (buf_insert(b, buf_len(b), block, (int)n) < 0) {
            errno = ENOMEM;
            bad = 1;
            break;
        }
    if (f && ferror(f)) bad = 1;
    if (bad) {
        int e = errno;
        fclose(f);
        buf_free(b);
        errno = e;
        return -1;
    }
    if (f) fclose(f);
    buf_free(d->b);
    d->b = b;
    forget_undo(d, 0);
    d->done = d->saved = d->typing = 0;
    d->at = d->mark = 0;
    d->goal = -1;
    doc_set_path(d, path);
    note_disk(d, f ? &st : NULL);       /* as it was before reading: a change in between counts as one */
    return f ? 0 : 1;
}

/* To a new file that then takes the place of the old one: a full disk loses nothing. */
int doc_save(struct doc *d)
{
    char temp[sizeof d->path + 8], block[4096];
    struct stat st;
    int at = 0, n, e, fd, direct = 0;
    FILE *f = NULL;

    snprintf(temp, sizeof temp, "%s.new~", d->path);
    fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC, stat(d->path, &st) == 0 ? st.st_mode & 0777 : 0666);
    if (fd >= 0) {
        f = fdopen(fd, "wb");
        if (!f) {
            close(fd);
            unlink(temp);
            errno = ENOMEM;
        }
    } else if (errno == EACCES || errno == EPERM || errno == ENAMETOOLONG) {
        direct = 1;                     /* only the file itself may be written; not on a full disk, that would empty it */
        f = fopen(d->path, "wb");
    }
    if (!f) return -1;
    while ((n = buf_read(d->b, at, block, sizeof block)) > 0 && fwrite(block, 1, (size_t)n, f) == (size_t)n) at += n;
    if (fclose(f) || at < buf_len(d->b)) {
        e = errno;
        if (!direct) unlink(temp);
        errno = e;
        return -1;
    }
    if (!direct && rename(temp, d->path) < 0) {
        e = errno;
        unlink(temp);
        errno = e;
        return -1;
    }
    note_disk(d, stat(d->path, &st) == 0 ? &st : NULL);
    d->saved = d->done;
    d->typing = 0;
    return 0;
}

static const char *rescue_name(const struct doc *d)
{
    static char name[sizeof d->path + 16];
    snprintf(name, sizeof name, "%s.rescue~", *d->path ? d->path : "unnamed");
    return name;
}

int doc_rescued(const struct doc *d)
{
    struct stat st;
    return stat(rescue_name(d), &st) == 0;
}

void doc_rescue(const struct doc *d)    /* takes no memory: there may be none */
{
    static char block[4096];
    int at = 0, n, fd;
    if (!doc_modified(d) || !buf_len(d->b)) return;
    fd = open(rescue_name(d), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return;
    while ((n = buf_read(d->b, at, block, sizeof block)) > 0 && write(fd, block, (size_t)n) == n) at += n;
    close(fd);
}

/* ---- places ---- */

void doc_where(struct doc *d, int at, int *line, int *column)
{
    int start, n, i, used, col = 0;
    *line = buf_line_of(d->b, at);
    n = fetch(d, *line, &start);
    for (i = 0; i < n && start + i < at; i += used) {
        if (d->line[i] == '\t') col += TAB - col % TAB, used = 1;
        else utf8_next(d->line + i, n - i, &used), col++;
    }
    *column = col;
}

int doc_place(struct doc *d, int line, int column)
{
    int start, n, i, used, col = 0, next;
    if (line < 0) return 0;
    if (line >= buf_lines(d->b)) return buf_len(d->b);
    n = fetch(d, line, &start);
    for (i = 0; i < n; i += used, col = next) {
        if (d->line[i] == '\t') next = col + TAB - col % TAB, used = 1;
        else utf8_next(d->line + i, n - i, &used), next = col + 1;
        if (column < next) return start + i + (column - col > next - 1 - column ? used : 0);
    }
    return start + n;
}

int doc_cells(struct doc *d, int line, int first, struct doc_cell *out, int max)
{
    int start, n, i, used, col = 0, from, to, count = 0;

    if (line >= buf_lines(d->b)) return 0;
    need_state(d, line);
    n = fetch(d, line, &start);
    colour(d->lang, d->lang ? d->state[line] : 0, d->line, n, d->kinds);
    doc_selection(d, &from, &to);
    for (i = 0; i <= n && col < first + max; i += used) {
        int width = 1, sel = start + i >= from && start + i < to;
        unsigned ch = ' ';
        used = 1;
        if (i == n) {                   /* a selected newline shows as one more blank */
            if (!sel || line == buf_lines(d->b) - 1) break;
        } else if (d->line[i] == '\t') {
            width = TAB - col % TAB;
        } else {
            ch = utf8_next(d->line + i, n - i, &used);
            if (ch < ' ' || ch == 127) ch = 0xb7;
        }
        for (; width--; col++)
            if (col >= first && count < max) {
                out[count].ch = (unsigned short)(ch > 0xffff ? 0xfffd : ch);
                out[count].kind = (unsigned char)(i < n ? d->kinds[i] : T_PLAIN);
                out[count++].selected = (unsigned char)sel;
            }
    }
    return count;
}

/* ---- keys ---- */

void doc_move(struct doc *d, int at, int keep_mark)
{
    d->at = at < 0 ? 0 : at > buf_len(d->b) ? buf_len(d->b) : at;
    if (!keep_mark) d->mark = d->at;
    d->goal = -1;
    d->typing = 0;
}

static int char_before(const struct doc *d, int at)
{
    int c;
    if (at > 0) at--;
    while (at > 0 && (c = buf_byte(d->b, at)) >= 0x80 && c < 0xc0) at--;
    return at;
}

static int char_after(const struct doc *d, int at)
{
    int c;
    if (at < buf_len(d->b)) at++;
    while ((c = buf_byte(d->b, at)) >= 0x80 && c < 0xc0) at++;
    return at;
}

static int word_before(const struct doc *d, int at)
{
    while (at > 0 && !is_word(buf_byte(d->b, at - 1))) at--;
    while (at > 0 && is_word(buf_byte(d->b, at - 1))) at--;
    return at;
}

static int word_after(const struct doc *d, int at)
{
    int n = buf_len(d->b);
    while (at < n && !is_word(buf_byte(d->b, at))) at++;
    while (at < n && is_word(buf_byte(d->b, at))) at++;
    return at;
}

static void vertical(struct doc *d, int lines, int keep)
{
    int line, col, goal, last = buf_lines(d->b) - 1;
    doc_where(d, d->at, &line, &col);
    goal = d->goal < 0 ? col : d->goal;
    line += lines;
    if (line < 0 || line > last) {
        doc_move(d, line < 0 ? 0 : buf_len(d->b), keep);
        return;
    }
    doc_move(d, doc_place(d, line, goal), keep);
    d->goal = goal;
}

/* Tab and shift+Tab on a selection of lines */
static void indent(struct doc *d, int out)
{
    int from, to, line, last, i;
    doc_selection(d, &from, &to);
    line = buf_line_of(d->b, from);
    last = buf_line_of(d->b, to);
    if (last > line && buf_line_start(d->b, last) == to) last--;
    d->group++;
    for (i = line; i <= last; i++) {
        int at = buf_line_start(d->b, i), n = 0;
        if (out) {
            if (buf_byte(d->b, at) == '\t') n = 1;
            else while (n < 4 && buf_byte(d->b, at + n) == ' ') n++;
            delete(d, at, n);
        } else if (buf_byte(d->b, at) != '\n' && at < buf_len(d->b)) {
            insert(d, at, "    ", 4, 0);
        }
    }
    d->mark = buf_line_start(d->b, line);
    d->at = buf_line_start(d->b, last + 1);
    d->goal = -1;
}

static void enter(struct doc *d)                /* with the indentation of the line */
{
    char b[101];
    int from, to, start, n = 1;
    doc_selection(d, &from, &to);
    start = buf_line_start(d->b, buf_line_of(d->b, from));
    b[0] = '\n';
    while (n < 100 && start + n - 1 < from) {
        int c = buf_byte(d->b, start + n - 1);
        if (c != ' ' && c != '\t') break;
        b[n++] = (char)c;
    }
    doc_insert(d, b, n);
}

int doc_key(struct doc *d, int usage, unsigned ch, int mods, int page)
{
    int keep = mods & MOD_SHIFT, ctrl = mods & MOD_CTRL, from, to, line, col;
    char b[4];

    if (mods & MOD_ALT) return 0;
    doc_selection(d, &from, &to);
    switch (usage) {
    case K_LEFT: doc_move(d, ctrl ? word_before(d, d->at) : from != to && !keep ? from : char_before(d, d->at), keep); return 1;
    case K_RIGHT: doc_move(d, ctrl ? word_after(d, d->at) : from != to && !keep ? to : char_after(d, d->at), keep); return 1;
    case K_UP: vertical(d, -1, keep); return 1;
    case K_DOWN: vertical(d, 1, keep); return 1;
    case K_PGUP: vertical(d, -page, keep); return 1;
    case K_PGDN: vertical(d, page, keep); return 1;
    case K_HOME:
        if (ctrl) {
            doc_move(d, 0, keep);
        } else {                        /* first to the text, then to the margin */
            int start = buf_line_start(d->b, buf_line_of(d->b, d->at)), i = start, c;
            while ((c = buf_byte(d->b, i)) == ' ' || c == '\t') i++;
            doc_move(d, d->at == i ? start : i, keep);
        }
        return 1;
    case K_END: doc_move(d, ctrl ? buf_len(d->b) : buf_line_end(d->b, buf_line_of(d->b, d->at)), keep); return 1;
    case K_BACKSPACE:
        if (from == to) {
            d->mark = ctrl ? word_before(d, d->at) : char_before(d, d->at);
            doc_where(d, d->at, &line, &col);
            /* back over an indentation of spaces, four at a time */
            if (!ctrl && col && col % 4 == 0 && d->at - buf_line_start(d->b, line) == col) {
                int k = 0;
                while (k < 4 && buf_byte(d->b, d->at - 1 - k) == ' ') k++;
                if (k == 4 && buf_find(d->b, buf_line_start(d->b, line), "    ", 4, 0) == buf_line_start(d->b, line)) d->mark = d->at - 4;
            }
        }
        if (d->at != d->mark) doc_insert(d, "", 0);
        return 1;
    case K_DELETE:
        if (from == to) d->mark = ctrl ? word_after(d, d->at) : char_after(d, d->at);
        if (d->at != d->mark) doc_insert(d, "", 0);
        return 1;
    default: break;
    }
    if (ctrl) {
        if (ch == 'a') d->mark = 0, d->at = buf_len(d->b), d->goal = -1, d->typing = 0;
        else if (ch == 'z') keep ? doc_redo(d) : doc_undo(d);
        else if (ch == 'y') doc_redo(d);
        else return 0;
        return 1;
    }
    if (ch == '\n') {
        enter(d);
        return 1;
    }
    if (ch == '\t') {
        if (keep || buf_line_of(d->b, from) != buf_line_of(d->b, to)) {
            indent(d, keep);
        } else if (strstr(d->path, "akefile") || strstr(d->path, ".mk")) {
            doc_insert(d, "\t", 1);
        } else {
            doc_where(d, from, &line, &col);
            doc_insert(d, "    ", 4 - col % 4);
        }
        return 1;
    }
    if (ch < ' ' || ch == 127) return 0;
    if (ch == ' ') d->typing = 0;       /* undo goes word by word */
    replace(d, b, utf8_put(b, ch), 1);
    return 1;
}

void doc_get(const struct doc *d, int from, int to, struct text *out)
{
    char b[1024];
    int n;
    while (from < to && (n = buf_read(d->b, from, b, to - from < 1024 ? to - from : 1024)) > 0) {
        text_add(out, b, n);
        from += n;
    }
}

int doc_find(struct doc *d, const char *needle, int back)
{
    int from, to, n = (int)strlen(needle), at;
    doc_selection(d, &from, &to);
    at = buf_find(d->b, back ? from : to, needle, n, back);
    if (at < 0) at = buf_find(d->b, back ? buf_len(d->b) : 0, needle, n, back);
    if (at < 0) return 0;
    doc_move(d, at + n, 0);
    d->mark = at;
    return 1;
}
