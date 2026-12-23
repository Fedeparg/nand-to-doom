/* Memory, string interning, token vectors and diagnostics. */
#include "ncpp.h"

int error_count;

static void out_of_memory(void) {
    fputs("ncpp: fatal error: out of memory\n", stderr);
    exit(1);
}

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p)
        out_of_memory();
    return p;
}

void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q)
        out_of_memory();
    return q;
}

char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = xmalloc(n);
    memcpy(p, s, n);
    return p;
}

static Sym **table;
static uint32_t table_size, table_used;
static size_t interned_bytes;

#define MAX_INTERNED ((size_t)64 << 20)

static void grow_table(void) {
    uint32_t size = table_size ? table_size * 2 : 1024, i;
    Sym **t = xmalloc(size * sizeof *t);
    for (i = 0; i < size; i++)
        t[i] = NULL;
    for (i = 0; i < table_size; i++) {
        Sym *s = table[i];
        while (s) {
            Sym *next = s->next;
            s->next = t[s->hash & (size - 1)];
            t[s->hash & (size - 1)] = s;
            s = next;
        }
    }
    free(table);
    table = t;
    table_size = size;
}

Sym *intern(const char *str, size_t len) {
    uint32_t h = 2166136261u;
    size_t i;
    Sym *s;
    for (i = 0; i < len; i++)
        h = (h ^ (unsigned char)str[i]) * 16777619u;
    if (table_size) {
        for (s = table[h & (table_size - 1)]; s; s = s->next)
            if (s->hash == h && s->len == len && memcmp(s->name, str, len) == 0)
                return s;
    }
    if (table_used >= table_size / 2)
        grow_table();
    /* Bound runaway stringification and pasting. */
    interned_bytes += len + sizeof *s;
    if (interned_bytes > MAX_INTERNED)
        fatal_at(0, "too much distinct token text", NULL);
    s = xmalloc(sizeof *s + len + 1);
    s->macro = NULL;
    s->hash = h;
    s->len = (uint32_t)len;
    memcpy(s->name, str, len);
    s->name[len] = '\0';
    s->next = table[h & (table_size - 1)];
    table[h & (table_size - 1)] = s;
    table_used++;
    return s;
}

Sym *intern_cstr(const char *s) { return intern(s, strlen(s)); }

#define MAX_TOKENS (1 << 20)

void tv_push(TokVec *v, Tok t) {
    if (v->n == v->cap) {
        if (v->cap >= MAX_TOKENS)
            fatal_at(t.line, "macro expansion or directive is too large", NULL);
        v->cap = v->cap ? v->cap * 2 : 8;
        v->v = xrealloc(v->v, (size_t)v->cap * sizeof *v->v);
    }
    v->v[v->n++] = t;
}

void tv_free(TokVec *v) {
    free(v->v);
    v->v = NULL;
    v->n = v->cap = 0;
}

void sb_add(StrBuf *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) {
        if (b->n + n > ((size_t)16 << 20))
            fatal_at(0, "string is too large", NULL);
        while (b->n + n + 1 > b->cap)
            b->cap = b->cap ? b->cap * 2 : 64;
        b->s = xrealloc(b->s, b->cap);
    }
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = '\0';
}

void sb_puts(StrBuf *b, const char *s) { sb_add(b, s, strlen(s)); }

void sb_putc(StrBuf *b, int c) {
    char ch = (char)c;
    sb_add(b, &ch, 1);
}

void sb_quoted(StrBuf *b, const char *s) {
    sb_putc(b, '"');
    for (; *s; s++) {
        if (*s == '\\' || *s == '"')
            sb_putc(b, '\\');
        sb_putc(b, *s);
    }
    sb_putc(b, '"');
}

#define MAX_ERRORS 50

void diag_at(int line, int is_error, const char *msg, const char *arg) {
    const char *file = include_depth() ? file_name() : NULL;
    if (file && line > 0)
        fprintf(stderr, "%s:%d: ", file, line + file_line_delta());
    else
        fprintf(stderr, "ncpp: ");
    fprintf(stderr, "%s: %s", is_error ? "error" : "warning", msg);
    if (arg)
        fprintf(stderr, " \"%s\"", arg);
    fputc('\n', stderr);
    if (is_error && ++error_count >= MAX_ERRORS) {
        fputs("ncpp: too many errors\n", stderr);
        exit(1);
    }
}

void error_at(int line, const char *msg, const char *arg) { diag_at(line, 1, msg, arg); }

void warn_at(int line, const char *msg, const char *arg) { diag_at(line, 0, msg, arg); }

void fatal_at(int line, const char *msg, const char *arg) {
    diag_at(line, 1, msg, arg);
    exit(1);
}
