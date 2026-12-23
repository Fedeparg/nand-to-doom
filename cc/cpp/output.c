/* Preprocessed text with GNU-style line markers. */
#include "ncpp.h"

int no_line_markers;
FILE *out_file;

static int out_line = 1; /* presumed line number of the current output line */
static int at_start = 1; /* nothing written on the current line */
static Sym *prev;        /* previous token on this line */
static int prev_from_file;

static void put(const char *s) {
    if (out_file)
        fputs(s, out_file);
}

static void newline(void) {
    put("\n");
    out_line++;
    at_start = 1;
    prev = NULL;
}

void out_marker(int line, int flag) {
    StrBuf b = {NULL, 0, 0};
    char num[32];

    if (!at_start)
        newline();
    out_line = line;
    if (no_line_markers)
        return;
    sprintf(num, "# %d ", line);
    sb_puts(&b, num);
    sb_quoted(&b, file_name());
    if (flag) {
        sprintf(num, " %d", flag);
        sb_puts(&b, num);
    }
    if (file_is_system())
        sb_puts(&b, " 3");
    sb_putc(&b, '\n');
    put(b.s);
    free(b.s);
}

/* Move the output to the given presumed line. */
static void sync_to(int line) {
    if (line == out_line)
        return;
    if (no_line_markers) {
        if (!at_start)
            newline();
        out_line = line;
        return;
    }
    if (!at_start)
        newline();
    if (line >= out_line && line - out_line < 8) {
        while (out_line < line)
            newline();
    } else {
        out_marker(line, 0);
    }
}

/* Would writing b right after a change how either one is read? */
static int would_paste(const Sym *a, const Sym *b) {
    StrBuf s = {NULL, 0, 0};
    int kind, result;

    if (a->name[0] == '.' && b->name[0] == '.')
        return 1; /* could become "..." with the next token */
    sb_add(&s, a->name, a->len);
    sb_add(&s, b->name, b->len);
    result = lex_span(s.s, &kind) != a->len;
    free(s.s);
    return result;
}

static void write_token(const Tok *t) {
    if (at_start) {
        /* keep a '#' produced by expansion from looking like a directive */
        if ((t->flags & TF_SPACE) || (t->s->name[0] == '#' && !asm_mode))
            put(" ");
    } else if ((t->flags & (TF_SPACE | TF_BOL)) ||
               (!(prev_from_file && (t->flags & TF_FILE)) && would_paste(prev, t->s))) {
        put(" ");
    }
    put(t->s->name);
    at_start = 0;
    prev = t->s;
    prev_from_file = (t->flags & TF_FILE) != 0;
}

void out_token(const Tok *t) {
    /* In assembly only a new source line ends a statement: what follows a
     * macro invocation spread over several lines stays with it, as in GCC. */
    if (!asm_mode || at_start || (t->flags & TF_BOL))
        sync_to(t->line + file_line_delta());
    write_token(t);
}

void out_pragma(const char *directive, const Tok *t, int n, int lineno) {
    int i;
    if (!at_start)
        newline();
    sync_to(lineno + file_line_delta());
    put("#");
    put(directive);
    for (i = 0; i < n; i++) {
        if (i == 0 || (t[i].flags & TF_SPACE))
            put(" ");
        put(t[i].s->name);
    }
    at_start = 0;
    newline();
}

void out_finish(void) {
    if (!at_start)
        newline();
}
