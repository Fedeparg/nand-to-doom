/* The file stack, directives, conditional inclusion and #include. */
#include "ncpp.h"

#define MAX_INCLUDE_DEPTH 200

PathList user_paths, system_paths;

typedef struct Cond {
    int line;
    int done; /* some group of this conditional was already processed */
    int seen_else;
} Cond;

/* Include guard detection. */
enum { G_START, G_INSIDE, G_AFTER, G_NONE };

typedef struct FileState {
    Source src;
    char *path; /* as opened; used to search for "" includes */
    char *name; /* presumed name: __FILE__ and line markers */
    int delta;  /* presumed line - physical line */
    int system;
    Cond *conds;
    int nconds, condcap;
    int guard_state;
    Sym *guard;
} FileState;

static FileState *files[MAX_INCLUDE_DEPTH];
static int nfiles;

/* Headers that need not be read again. */
typedef struct Seen {
    struct Seen *next;
    char *path;
    Sym *guard;
    int once;
} Seen;

static Seen *seen;

typedef struct Dep {
    char *path;
    int system;
} Dep;

static Dep *deps;
static int ndeps, depcap;

static FileState *top(void) { return files[nfiles - 1]; }

int include_depth(void) { return nfiles; }
const char *file_name(void) { return nfiles ? top()->name : "<command-line>"; }
int file_line_delta(void) { return nfiles ? top()->delta : 0; }
int file_is_system(void) { return nfiles ? top()->system : 0; }

static Seen *find_seen(const char *path) {
    Seen *s;
    for (s = seen; s; s = s->next)
        if (strcmp(s->path, path) == 0)
            return s;
    return NULL;
}

static Seen *add_seen(const char *path) {
    Seen *s = find_seen(path);
    if (!s) {
        s = xmalloc(sizeof *s);
        s->path = xstrdup(path);
        s->guard = NULL;
        s->once = 0;
        s->next = seen;
        seen = s;
    }
    return s;
}

void pragma_once_current(void) { add_seen(top()->path)->once = 1; }

void add_dependency(const char *path, int system) {
    int i;
    for (i = 0; i < ndeps; i++)
        if (strcmp(deps[i].path, path) == 0)
            return;
    if (ndeps == depcap) {
        depcap = depcap ? depcap * 2 : 16;
        deps = xrealloc(deps, (size_t)depcap * sizeof *deps);
    }
    deps[ndeps].path = xstrdup(path);
    deps[ndeps].system = system;
    ndeps++;
}

/* Quote a file name for make. Returns the number of columns written. */
static size_t make_name(FILE *f, const char *s) {
    size_t n = 0;
    for (; *s; s++, n++) {
        if (*s == ' ' || *s == '\t' || *s == '#') {
            fputc('\\', f);
            n++;
        } else if (*s == '$') {
            fputc('$', f);
            n++;
        }
        fputc(*s, f);
    }
    return n;
}

void write_dependencies(FILE *f, const char *target, int no_system, int phony) {
    size_t col = strlen(target) + 1;
    int i;
    fprintf(f, "%s:", target);
    for (i = 0; i < ndeps; i++) {
        if (no_system && deps[i].system)
            continue;
        if (col + strlen(deps[i].path) > 72) {
            fputs(" \\\n", f);
            col = 0;
        }
        fputc(' ', f);
        col += 1 + make_name(f, deps[i].path);
    }
    fputc('\n', f);
    if (phony)
        for (i = 1; i < ndeps; i++) {
            if (no_system && deps[i].system)
                continue;
            make_name(f, deps[i].path);
            fputs(":\n", f);
        }
}

static void push_state(const char *path, const char *data, size_t len, int system) {
    FileState *fs = xmalloc(sizeof *fs);
    memset(fs, 0, sizeof *fs);
    source_init(&fs->src, data, len);
    fs->path = xstrdup(path);
    fs->name = xstrdup(path);
    fs->system = system;
    files[nfiles++] = fs;
}

static char *read_all(const char *path, size_t *len) {
    FILE *f = strcmp(path, "-") == 0 ? stdin : fopen(path, "rb");
    char *data = NULL;
    size_t n = 0, cap = 0;

    if (!f)
        return NULL;
    for (;;) {
        size_t got;
        if (n == cap) {
            if (cap >= ((size_t)32 << 20))
                fatal_at(0, "file is too large:", path);
            cap = cap ? cap * 2 : 4096;
            data = xrealloc(data, cap);
        }
        got = fread(data + n, 1, cap - n, f);
        n += got;
        if (!got)
            break;
    }
    if (ferror(f)) { /* e.g. a directory */
        free(data);
        data = NULL;
    }
    if (f != stdin)
        fclose(f);
    *len = n;
    return data;
}

int push_file(const char *path, int system, int lineno) {
    size_t len;
    char *data;

    if (nfiles >= MAX_INCLUDE_DEPTH)
        fatal_at(lineno, "#include nested too deeply", path);
    data = read_all(path, &len);
    if (!data)
        return 0;
    push_state(strcmp(path, "-") == 0 ? "<stdin>" : path, data, len, system);
    free(data);
    return 1;
}

void push_buffer(const char *name, const char *data) {
    push_state(name, data, strlen(data), 0);
}

void pop_file(void) {
    FileState *fs = top();
    if (fs->nconds)
        error_at(fs->conds[fs->nconds - 1].line, "unterminated conditional directive", NULL);
    if (fs->guard_state == G_AFTER)
        add_seen(fs->path)->guard = fs->guard;
    nfiles--;
    source_free(&fs->src);
    free(fs->conds);
    free(fs->path);
    free(fs->name);
    free(fs);
}

/* A readable file; a directory of the same name does not stop the search. */
static int file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    int ok;
    if (!f)
        return 0;
    ok = fgetc(f) != EOF || !ferror(f);
    fclose(f);
    return ok;
}

/* dir[0..dirlen) + name, with a single '/' between them. */
static void join(StrBuf *b, const char *dir, size_t dirlen, const char *name) {
    b->n = 0;
    sb_add(b, dir, dirlen);
    while (b->n > 1 && b->s[b->n - 1] == '/')
        b->n--;
    if (b->n && b->s[b->n - 1] != '/')
        sb_putc(b, '/');
    sb_puts(b, name);
}

static int search(const PathList *list, const char *name, StrBuf *path, int *system) {
    int i;
    for (i = 0; i < list->n; i++) {
        join(path, list->v[i].dir, strlen(list->v[i].dir), name);
        if (file_exists(path->s)) {
            *system = list->v[i].system;
            return 1;
        }
    }
    return 0;
}

void do_include(const char *name, int angled, int lineno) {
    StrBuf path = {NULL, 0, 0};
    int found = 0, system = 0;
    Seen *s;

    if (!*name) {
        error_at(lineno, "empty file name in #include", NULL);
        return;
    }
    if (name[0] == '/') {
        sb_puts(&path, name);
        found = file_exists(name);
    } else {
        if (!angled) {
            const char *from = top()->path;
            const char *slash = strrchr(from, '/');
            join(&path, from, slash ? (size_t)(slash - from) + 1 : 0, name);
            found = file_exists(path.s);
            system = top()->system;
        }
        if (!found)
            found = search(&user_paths, name, &path, &system);
        if (!found)
            found = search(&system_paths, name, &path, &system);
    }
    if (!found)
        fatal_at(lineno, "include file not found:", name);
    add_dependency(path.s, system);
    s = find_seen(path.s);
    if (!s || (!s->once && !(s->guard && s->guard->macro))) {
        if (!push_file(path.s, system, lineno))
            fatal_at(lineno, "cannot read", path.s);
        out_marker(1, 1);
    }
    free(path.s);
}

/* ---- directives ---- */

static void read_line(TokVec *line) {
    Tok t;
    for (;;) {
        lex_token(&top()->src, &t, 1);
        if (t.kind == TK_EOL)
            break;
        tv_push(line, t);
    }
}

static void discard_line(void) {
    Tok t;
    do
        lex_token(&top()->src, &t, 1);
    while (t.kind != TK_EOL);
}

static void extra_tokens(const char *directive, int lineno) {
    Tok t;
    lex_token(&top()->src, &t, 1);
    if (t.kind != TK_EOL && !asm_mode)
        warn_at(lineno, "extra tokens at end of directive", directive);
    while (t.kind != TK_EOL)
        lex_token(&top()->src, &t, 1);
}

/* Macro name of #ifdef, #ifndef, #undef; NULL if missing. */
static Sym *directive_name(const char *directive, int lineno) {
    Tok t;
    lex_token(&top()->src, &t, 1);
    if (t.kind != TK_IDENT) {
        error_at(lineno, "macro name missing in directive", directive);
        if (t.kind != TK_EOL)
            discard_line();
        return NULL;
    }
    extra_tokens(directive, lineno);
    return t.s;
}

static void push_cond(int lineno, int done) {
    FileState *fs = top();
    if (fs->nconds == fs->condcap) {
        if (fs->condcap >= 4096)
            fatal_at(lineno, "conditionals nested too deeply", NULL);
        fs->condcap = fs->condcap ? fs->condcap * 2 : 8;
        fs->conds = xrealloc(fs->conds, (size_t)fs->condcap * sizeof *fs->conds);
    }
    fs->conds[fs->nconds].line = lineno;
    fs->conds[fs->nconds].done = done;
    fs->conds[fs->nconds].seen_else = 0;
    fs->nconds++;
}

/* The condition of a #if or #elif, read from the current line. */
static int condition(int lineno) {
    TokVec line = {NULL, 0, 0};
    int v;
    read_line(&line);
    v = eval_condition(&line, lineno);
    tv_free(&line);
    return v;
}

static void leave_cond(void) {
    FileState *fs = top();
    fs->nconds--;
    if (fs->guard_state == G_INSIDE && fs->nconds == 0)
        fs->guard_state = G_AFTER;
}

/* Skip lines until a group of the innermost conditional has to be processed
 * or the conditional ends. */
static void skip_group(void) {
    int depth = 0;
    Tok t;

    for (;;) {
        FileState *fs = top();
        Cond *c = &fs->conds[fs->nconds - 1];
        const char *d;

        lex_token(&fs->src, &t, 0);
        if (t.kind == TK_EOF)
            return; /* pop_file reports the unterminated conditional */
        if (!(t.flags & TF_BOL) || !is_hash(&t))
            continue;
        lex_token(&fs->src, &t, 1);
        if (t.kind != TK_IDENT) {
            if (t.kind != TK_EOL)
                discard_line();
            continue;
        }
        d = t.s->name;
        if (!strcmp(d, "if") || !strcmp(d, "ifdef") || !strcmp(d, "ifndef")) {
            depth++;
        } else if (!strcmp(d, "endif")) {
            if (!depth) {
                extra_tokens(d, t.line);
                leave_cond();
                return;
            }
            depth--;
        } else if (!depth && (!strcmp(d, "else") || !strcmp(d, "elif"))) {
            int is_else = d[2] == 's';
            if (fs->nconds == 1 && fs->guard_state == G_INSIDE)
                fs->guard_state = G_NONE;
            if (c->seen_else)
                error_at(t.line, "directive after #else:", d);
            if (is_else) {
                c->seen_else = 1;
                extra_tokens(d, t.line);
                if (!c->done) {
                    c->done = 1;
                    return;
                }
                continue;
            }
            if (!c->done && condition(t.line)) {
                c = &fs->conds[fs->nconds - 1];
                c->done = 1;
                return;
            }
        }
        discard_line();
    }
}

static void do_conditional(int lineno, int value) {
    push_cond(lineno, value);
    if (!value)
        skip_group();
}

/* "#if !defined X" or "#if !defined(X)" also guards a header. */
static Sym *guard_of_if(const TokVec *line) {
    const Tok *t = line->v;
    if (line->n == 3 && is_punct(&t[0], "!") && !strcmp(t[1].s->name, "defined") &&
        t[2].kind == TK_IDENT)
        return t[2].s;
    if (line->n == 5 && is_punct(&t[0], "!") && !strcmp(t[1].s->name, "defined") &&
        is_punct(&t[2], "(") && t[3].kind == TK_IDENT && is_punct(&t[4], ")"))
        return t[3].s;
    return NULL;
}

static void directive_include(int lineno) {
    StrBuf name = {NULL, 0, 0};
    int angled = 0;

    sb_add(&name, "", 0);
    if (lex_header_name(&top()->src, &name, &angled)) {
        extra_tokens("include", lineno);
    } else { /* computed include */
        TokVec line = {NULL, 0, 0}, ex = {NULL, 0, 0};
        int i = 0, ok = 0;
        read_line(&line);
        expand_list(line.v, line.n, &ex);
        if (ex.n && ex.v[0].kind == TK_STR && ex.v[0].s->name[0] == '"') {
            sb_add(&name, ex.v[0].s->name + 1, ex.v[0].s->len - 2);
            i = 1;
            ok = 1;
        } else if (ex.n && is_punct(&ex.v[0], "<")) {
            angled = 1;
            for (i = 1; i < ex.n && !is_punct(&ex.v[i], ">"); i++) {
                if (i > 1 && (ex.v[i].flags & TF_SPACE))
                    sb_putc(&name, ' ');
                sb_add(&name, ex.v[i].s->name, ex.v[i].s->len);
            }
            ok = i < ex.n;
            i++;
        }
        if (ok && i < ex.n)
            warn_at(lineno, "extra tokens at end of directive", "include");
        tv_free(&line);
        tv_free(&ex);
        if (!ok) {
            error_at(lineno, "#include expects \"FILENAME\" or <FILENAME>", NULL);
            free(name.s);
            return;
        }
    }
    do_include(name.s, angled, lineno);
    free(name.s);
}

static int all_digits(const char *s) {
    for (; *s; s++)
        if (!isdigit((unsigned char)*s))
            return 0;
    return 1;
}

/* #line, or a GNU line marker "# 12 "file" flags". */
static void directive_line(TokVec *line, int lineno, int marker) {
    TokVec ex = {NULL, 0, 0};
    const char *p;
    uint32_t n = 0; /* clamped so that line + delta stays within an int */
    FileState *fs = top();

    if (!marker) {
        expand_list(line->v, line->n, &ex);
        line = &ex;
    }
    if (!line->n || line->v[0].kind != TK_NUM || !all_digits(line->v[0].s->name)) {
        error_at(lineno, "#line expects a line number", NULL);
        goto out;
    }
    for (p = line->v[0].s->name; *p; p++) {
        if (n > 210000000u) {
            error_at(lineno, "line number out of range", NULL);
            goto out;
        }
        n = n * 10 + (uint32_t)(*p - '0');
    }
    if (line->n > 1) {
        const Sym *s = line->v[1].s;
        StrBuf b = {NULL, 0, 0};
        if (line->v[1].kind != TK_STR || s->name[0] != '"') {
            error_at(lineno, "invalid file name in #line", NULL);
            goto out;
        }
        sb_add(&b, "", 0);
        for (p = s->name + 1; p < s->name + s->len - 1; p++) {
            if (*p == '\\' && (p[1] == '\\' || p[1] == '"'))
                p++;
            sb_putc(&b, *p);
        }
        free(fs->name);
        fs->name = b.s;
    }
    /* The number names the line that follows the directive. */
    {
        size_t i;
        int next = fs->src.line;
        for (i = fs->src.isplice; i < fs->src.nsplice && fs->src.splices[i] <= fs->src.pos; i++)
            next++;
        next++;
        fs->delta = (int)n - next;
        out_marker((int)n, 0);
    }
out:
    tv_free(&ex);
}

static void message_directive(const char *directive, int is_error, int lineno) {
    TokVec line = {NULL, 0, 0};
    StrBuf b = {NULL, 0, 0};
    int i;

    read_line(&line);
    sb_puts(&b, "#");
    sb_puts(&b, directive);
    for (i = 0; i < line.n; i++) {
        if (i == 0 || (line.v[i].flags & TF_SPACE))
            sb_putc(&b, ' ');
        sb_add(&b, line.v[i].s->name, line.v[i].s->len);
    }
    diag_at(lineno, is_error, b.s, NULL);
    free(b.s);
    tv_free(&line);
}

static void directive_pragma(int lineno) {
    TokVec line = {NULL, 0, 0};
    read_line(&line);
    if (line.n == 1 && !strcmp(line.v[0].s->name, "once"))
        pragma_once_current();
    else if (!macro_stack_pragma(line.v, line.n))
        out_pragma("pragma", line.v, line.n, lineno);
    tv_free(&line);
}

static const char *const directive_names[] = {
    "define", "undef", "include", "if",    "ifdef",   "ifndef", "elif",
    "else",   "endif", "line",    "error", "warning", "pragma", "ident"};

enum { D_DEFINE, D_UNDEF, D_INCLUDE, D_IF, D_IFDEF, D_IFNDEF, D_ELIF, D_ELSE, D_ENDIF, D_LINE,
       D_ERROR, D_WARNING, D_PRAGMA, D_IDENT, D_COUNT };

/* Handle the directive introduced by hash. Returns 0 if, in assembler mode,
 * the '#' turns out to be ordinary text. */
static int directive(const Tok *hash) {
    FileState *fs = top();
    Source saved = fs->src;
    Tok t;
    TokVec line = {NULL, 0, 0};
    int lineno = hash->line, d = D_COUNT, state = fs->guard_state;

    lex_token(&fs->src, &t, 1);
    if (t.kind == TK_EOL) {
        if (state != G_INSIDE)
            fs->guard_state = G_NONE;
        return 1; /* null directive */
    }
    if (t.kind == TK_IDENT)
        for (d = 0; d < D_COUNT; d++)
            if (!strcmp(t.s->name, directive_names[d]))
                break;
    if (d == D_COUNT) {
        if (asm_mode) {
            fs->src = saved;
            return 0;
        }
        if (state != G_INSIDE)
            fs->guard_state = G_NONE;
        if (t.kind == TK_NUM) { /* line marker in preprocessed input */
            tv_push(&line, t);
            read_line(&line);
            directive_line(&line, lineno, 1);
            tv_free(&line);
        } else {
            error_at(lineno, "invalid preprocessing directive", t.s->name);
            discard_line();
        }
        return 1;
    }
    /* Anything but the guard itself outside the guard spoils it. */
    if (state == G_AFTER)
        fs->guard_state = G_NONE;
    else if (state == G_START && d != D_IFNDEF && d != D_IF)
        fs->guard_state = G_NONE;

    switch (d) {
    case D_DEFINE:
        read_line(&line);
        macro_define(&line, lineno);
        break;
    case D_UNDEF: {
        Sym *name = directive_name("undef", lineno);
        if (name)
            macro_undef(name, lineno);
        break;
    }
    case D_INCLUDE:
        directive_include(lineno);
        break;
    case D_IF: {
        Sym *guard;
        int v;
        read_line(&line);
        guard = guard_of_if(&line);
        if (state == G_START) {
            fs->guard_state = guard ? G_INSIDE : G_NONE;
            fs->guard = guard;
        }
        v = eval_condition(&line, lineno);
        do_conditional(lineno, v);
        break;
    }
    case D_IFDEF:
    case D_IFNDEF: {
        Sym *name = directive_name(directive_names[d], lineno);
        if (state == G_START) {
            fs->guard_state = name && d == D_IFNDEF ? G_INSIDE : G_NONE;
            fs->guard = name;
        }
        do_conditional(lineno, name && (name->macro != NULL) == (d == D_IFDEF));
        break;
    }
    case D_ELIF:
    case D_ELSE: {
        Cond *c;
        if (!fs->nconds) {
            error_at(lineno, "directive without #if:", directive_names[d]);
            discard_line();
            break;
        }
        c = &fs->conds[fs->nconds - 1];
        if (fs->nconds == 1 && fs->guard_state == G_INSIDE)
            fs->guard_state = G_NONE;
        if (c->seen_else)
            error_at(lineno, "directive after #else:", directive_names[d]);
        if (d == D_ELSE) {
            c->seen_else = 1;
            extra_tokens("else", lineno);
        } else {
            discard_line();
        }
        c->done = 1;
        skip_group();
        break;
    }
    case D_ENDIF:
        if (!fs->nconds) {
            error_at(lineno, "#endif without #if", NULL);
            discard_line();
            break;
        }
        extra_tokens("endif", lineno);
        leave_cond();
        break;
    case D_LINE:
        read_line(&line);
        directive_line(&line, lineno, 0);
        break;
    case D_ERROR:
        message_directive("error", 1, lineno);
        break;
    case D_WARNING:
        message_directive("warning", 0, lineno);
        break;
    case D_IDENT: /* GNU: passed through for the compiler to ignore */
        read_line(&line);
        out_pragma("ident", line.v, line.n, lineno);
        break;
    default:
        directive_pragma(lineno);
        break;
    }
    tv_free(&line);
    return 1;
}

void file_token(Tok *t) {
    for (;;) {
        /* #include changes the current file, so look it up every time. */
        FileState *fs = top();
        lex_token(&fs->src, t, 0);
        if (t->kind == TK_EOF)
            return;
        if ((t->flags & TF_BOL) && is_hash(t)) {
            if (directive(t))
                continue;
        }
        if (fs->guard_state != G_INSIDE)
            fs->guard_state = G_NONE;
        if (t->kind == TK_OTHER && (t->s->name[0] == '\'' || t->s->name[0] == '"') && !asm_mode)
            warn_at(t->line, "missing terminating quote character", NULL);
        return;
    }
}

int file_peek_lparen(void) {
    Source saved;
    Tok t;
    if (!nfiles)
        return 0;
    saved = top()->src;
    lex_token(&top()->src, &t, 0);
    top()->src = saved;
    return is_punct(&t, "(");
}
