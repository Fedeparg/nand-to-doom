/* Macro definition and replacement (C99 6.10.3).
 *
 * Expansions are a stack of token lists ("contexts"). A macro is disabled
 * while its replacement list is on the stack; an identifier naming a disabled
 * macro is painted blue for good when it is read. Arguments are expanded on
 * their own behind a barrier context. */
#include "ncpp.h"

int if_mode;

typedef struct Context {
    TokVec toks;
    int pos;
    Macro *m;
    int barrier;
    int trail;    /* white space after the last token: carry_flags at the end */
    int vanished; /* the expansion gave nothing: carry_break at the end */
} Context;

static Context *ctx;
static int nctx, ctxcap;
static size_t live_tokens; /* tokens held by all contexts */
static int prescan_depth;
/* White space (and the start of a line) in front of something that expanded to
 * nothing moves on to the token read next, so that it is not glued to the one
 * before. */
static int carry_flags;
/* Something vanished: the next token was not really next to the one before. */
static int carry_break;

#define MAX_LIVE_TOKENS ((size_t)1 << 21)
#define MAX_PRESCAN 256

int is_punct(const Tok *t, const char *p) { return t->kind == TK_PUNCT && strcmp(t->s->name, p) == 0; }

int is_hash(const Tok *t) { return is_punct(t, "#") || is_punct(t, "%:"); }

static int is_paste(const Tok *t) { return is_punct(t, "##") || is_punct(t, "%:%:"); }

static void push_context(TokVec toks, Macro *m, int barrier) {
    if (nctx == ctxcap) {
        ctxcap = ctxcap ? ctxcap * 2 : 16;
        ctx = xrealloc(ctx, (size_t)ctxcap * sizeof *ctx);
    }
    live_tokens += (size_t)toks.n;
    if (live_tokens > MAX_LIVE_TOKENS || nctx > 20000)
        fatal_at(toks.n ? toks.v[0].line : 0, "macro expansion is too deep", NULL);
    ctx[nctx].toks = toks;
    ctx[nctx].pos = 0;
    ctx[nctx].m = m;
    ctx[nctx].barrier = barrier;
    ctx[nctx].trail = ctx[nctx].vanished = 0;
    nctx++;
    if (m)
        m->disabled++;
}

static void pop_context(void) {
    Context *c = &ctx[--nctx];
    if (c->m)
        c->m->disabled--;
    live_tokens -= (size_t)c->toks.n;
    tv_free(&c->toks);
}

static void eof_token(Tok *t) {
    t->kind = TK_EOF;
    t->flags = 0;
    t->line = 0;
    t->s = intern("", 0);
}

static void apply_carry(Tok *t) {
    t->flags |= (unsigned char)carry_flags;
    if (carry_break)
        t->flags = (unsigned char)((t->flags & ~TF_FILE) | TF_AFTERGONE);
    carry_flags = carry_break = 0;
}

static void next_raw(Tok *t) {
    while (nctx) {
        Context *c = &ctx[nctx - 1];
        if (c->pos < c->toks.n) {
            *t = c->toks.v[c->pos++];
            if (t->kind == TK_IDENT && t->s->macro && t->s->macro->disabled)
                t->flags |= TF_NOEXPAND;
            apply_carry(t);
            return;
        }
        if (c->barrier) {
            eof_token(t);
            return;
        }
        carry_flags |= c->trail;
        carry_break |= c->vanished;
        pop_context();
    }
    file_token(t);
    if (t->kind != TK_EOF)
        apply_carry(t);
}

/* Is the next token "("? Nothing is consumed. */
static int peek_lparen(void) {
    int i;
    for (i = nctx - 1; i >= 0; i--) {
        if (ctx[i].pos < ctx[i].toks.n)
            return is_punct(&ctx[i].toks.v[ctx[i].pos], "(");
        if (ctx[i].barrier)
            return 0;
    }
    return file_peek_lparen();
}

/* Returns the white space left over at the end (after it, something vanished). */
int expand_list(const Tok *in, int n, TokVec *out) {
    TokVec copy = {NULL, 0, 0};
    int i, base, trail, saved_flags = carry_flags, saved_break = carry_break;
    Tok t;

    carry_flags = carry_break = 0;
    for (i = 0; i < n; i++) {
        Tok t1 = in[i];
        t1.flags &= (unsigned char)~TF_AFTERGONE;
        tv_push(&copy, t1);
    }
    if (++prescan_depth > MAX_PRESCAN)
        fatal_at(n ? in[0].line : 0, "macro arguments are nested too deeply", NULL);
    base = nctx;
    push_context(copy, NULL, 1);
    for (;;) {
        next_expanded(&t);
        if (t.kind == TK_EOF)
            break;
        tv_push(out, t);
    }
    trail = carry_flags & (TF_SPACE | TF_BOL);
    carry_flags = saved_flags;
    carry_break = saved_break;
    while (nctx > base)
        pop_context();
    prescan_depth--;
    return trail;
}

static Tok make_tok(int kind, Sym *s, const Tok *like) {
    Tok t;
    t.kind = (unsigned char)kind;
    t.s = s;
    t.line = like->line;
    t.flags = (unsigned char)(like->flags & (TF_SPACE | TF_BOL));
    return t;
}

static Tok stringify(const TokVec *arg, const Tok *like) {
    StrBuf b = {NULL, 0, 0};
    Tok t;
    int i;

    sb_putc(&b, '"');
    for (i = 0; i < arg->n; i++) {
        const Tok *a = &arg->v[i];
        const char *p;
        int literal = a->kind == TK_STR || a->kind == TK_CHAR;
        if (i && (a->flags & (TF_SPACE | TF_BOL)))
            sb_putc(&b, ' ');
        for (p = a->s->name; *p; p++) {
            if (literal && (*p == '\\' || *p == '"'))
                sb_putc(&b, '\\');
            sb_putc(&b, *p);
        }
    }
    /* A final unpaired backslash would swallow the closing quote. */
    for (i = 0; (size_t)i + 1 < b.n && b.s[b.n - 1 - (size_t)i] == '\\'; i++)
        ;
    if (i & 1) {
        warn_at(like->line, "invalid string literal, ignoring final '\\'", NULL);
        b.n--;
    }
    sb_putc(&b, '"');
    t = make_tok(TK_STR, intern(b.s, b.n), like);
    free(b.s);
    return t;
}

/* Concatenate left and right; append the result to out in place of left. */
static void paste(TokVec *out, Tok right) {
    Tok *left = &out->v[out->n - 1];
    StrBuf b = {NULL, 0, 0};
    int kind;
    size_t n;

    if (right.kind == TK_PLACEMARKER)
        return;
    if (left->kind == TK_PLACEMARKER) {
        right.flags = (unsigned char)(left->flags | (right.flags & TF_NOEXPAND));
        *left = right;
        return;
    }
    sb_add(&b, left->s->name, left->s->len);
    sb_add(&b, right.s->name, right.s->len);
    n = lex_span(b.s, &kind);
    if (n == b.n && kind != TK_OTHER) {
        left->s = intern(b.s, b.n);
        left->kind = (unsigned char)kind;
        left->flags &= (unsigned char)~TF_NOEXPAND;
    } else {
        if (!asm_mode)
            error_at(left->line, "pasting does not give a valid preprocessing token:", b.s);
        tv_push(out, right);
    }
    free(b.s);
}

typedef struct Arg {
    TokVec raw, expanded;
    int done;
    int trail; /* white space after the last token of expanded */
} Arg;

static void append_raw(TokVec *out, const TokVec *arg, const Tok *like) {
    int i;
    if (!arg->n) {
        tv_push(out, make_tok(TK_PLACEMARKER, like->s, like));
        return;
    }
    for (i = 0; i < arg->n; i++) {
        Tok t = arg->v[i];
        if (!i)
            t.flags = (unsigned char)(like->flags | (t.flags & TF_NOEXPAND));
        tv_push(out, t);
    }
}

static void append_expanded(TokVec *out, Arg *a, const Tok *like) {
    int i;
    if (!a->done) {
        unsigned char first = a->raw.n ? a->raw.v[0].flags : 0;
        a->done = 1;
        if (a->raw.n) /* white space before an argument is not part of it */
            a->raw.v[0].flags &= (unsigned char)~(TF_SPACE | TF_BOL);
        a->trail = expand_list(a->raw.v, a->raw.n, &a->expanded);
        if (a->raw.n) /* but ", ## __VA_ARGS__" inserts it as it was written */
            a->raw.v[0].flags = first;
    }
    if (!a->expanded.n)
        tv_push(out, make_tok(TK_PLACEMARKER, like->s, like));
    for (i = 0; i < a->expanded.n; i++) {
        Tok t = a->expanded.v[i];
        if (!i) {
            /* "E x" with E empty starts with a space of its own */
            int own = (t.flags & TF_AFTERGONE) && (t.flags & (TF_SPACE | TF_BOL));
            t.flags = (unsigned char)((t.flags & TF_NOEXPAND) | (like->flags & TF_SPACE) |
                                      (own ? TF_SPACE | TF_AFTERGONE : 0));
        }
        tv_push(out, t);
    }
    if (a->trail) {
        Tok t = make_tok(TK_PLACEMARKER, like->s, like);
        t.flags = TF_SPACE;
        tv_push(out, t);
    }
}

/* Push the replacement of m. va_given: the variable arguments were present. */
static void substitute(Macro *m, Arg *args, int va_given, const Tok *name) {
    TokVec out = {NULL, 0, 0};
    int i, n, own, space = 0;

    for (i = 0; i < m->nbody; i++) {
        const Tok *t = &m->body[i];
        int p = m->param_of[i];
        if (m->funclike && is_hash(t)) { /* checked at definition time */
            tv_push(&out, stringify(&args[m->param_of[i + 1]].raw, t));
            i++;
        } else if (is_paste(t)) {
            const Tok *r = &m->body[++i];
            int rp = m->param_of[i];
            if (rp >= 0 && m->variadic && rp == m->nparams - 1 && out.n &&
                is_punct(&out.v[out.n - 1], ",") &&
                !(i + 1 < m->nbody && is_paste(&m->body[i + 1]))) {
                /* GNU ", ## __VA_ARGS__": drop the comma when there is nothing.
                 * Followed by another "##" it is an ordinary (invalid) paste. */
                if (!va_given)
                    out.n--;
                else /* as they are: like any operand of "##", not expanded first */
                    for (n = 0; n < args[rp].raw.n; n++)
                        tv_push(&out, args[rp].raw.v[n]);
            } else if (rp >= 0) {
                TokVec rhs = {NULL, 0, 0};
                int k;
                append_raw(&rhs, &args[rp].raw, r);
                paste(&out, rhs.v[0]);
                for (k = 1; k < rhs.n; k++)
                    tv_push(&out, rhs.v[k]);
                tv_free(&rhs);
            } else if (m->funclike && is_hash(r)) {
                Tok s = stringify(&args[m->param_of[i + 1]].raw, r);
                i++;
                paste(&out, s);
            } else {
                paste(&out, *r);
            }
        } else if (p >= 0) {
            if (i + 1 < m->nbody && is_paste(&m->body[i + 1]))
                append_raw(&out, &args[p].raw, t);
            else
                append_expanded(&out, &args[p], t);
        } else {
            tv_push(&out, *t);
        }
    }

    for (i = n = 0; i < out.n; i++) {
        Tok t = out.v[i];
        if (t.kind == TK_PLACEMARKER) {
            space |= t.flags & TF_SPACE;
            continue;
        }
        own = i || (t.flags & TF_AFTERGONE);
        t.line = name->line;
        t.flags &= (unsigned char)~(TF_FILE | TF_BOL | TF_AFTERGONE);
        t.flags |= TF_REPLACED;
        if (!n)
            t.flags = (unsigned char)((t.flags & (TF_NOEXPAND | TF_REPLACED)) |
                                      /* its own space counts after something empty */
                                      (own ? t.flags & TF_SPACE : 0) |
                                      (i ? TF_AFTERGONE : 0) |
                                      (name->flags & (TF_SPACE | TF_BOL | TF_AFTERGONE)));
        t.flags |= (unsigned char)space;
        space = 0;
        out.v[n++] = t;
    }
    if (!n)
        space |= name->flags & (TF_SPACE | TF_BOL);
    out.n = n;
    push_context(out, m, 0);
    ctx[nctx - 1].trail = space;
    ctx[nctx - 1].vanished = !n;
}

/* Read the arguments after "(". Returns 0 on error. */
static int collect_args(Macro *m, Arg *args, int *va_given, const Tok *name) {
    int depth = 0, cur = 0, given = 1, total = 0;
    Tok t;

    next_raw(&t); /* "(" */
    for (;;) {
        next_raw(&t);
        if (t.kind == TK_EOF) {
            error_at(name->line, "unterminated argument list invoking macro", name->s->name);
            return 0;
        }
        if (t.flags & TF_BOL)
            t.flags |= TF_SPACE;
        /* If the macro name is itself the product of a replacement, __LINE__
         * in the arguments means the line of the outermost invocation (as in
         * GCC, which keeps the real lines while expanding an argument). */
        if ((name->flags & TF_REPLACED) && !prescan_depth)
            t.line = name->line;
        if (is_punct(&t, "(")) {
            depth++;
        } else if (is_punct(&t, ")")) {
            if (!depth)
                break;
            depth--;
        } else if (is_punct(&t, ",") && !depth &&
                   !(m->variadic && cur == m->nparams - 1)) {
            cur++;
            given++;
            continue;
        }
        if (cur < m->nparams)
            tv_push(&args[cur].raw, t);
        if (++total > (1 << 20))
            fatal_at(name->line, "macro argument list is too long", NULL);
    }

    if (!m->nparams) {
        if (given > 1 || total) {
            error_at(name->line, "arguments given to macro that takes none:", name->s->name);
            return 0;
        }
        return 1;
    }
    *va_given = m->variadic && given == m->nparams;
    if (given == m->nparams - 1 && m->variadic) {
        /* variable arguments omitted entirely: allowed, as GCC does */
    } else if (given != m->nparams) {
        error_at(name->line,
                 given < m->nparams ? "too few arguments for macro" : "too many arguments for macro",
                 name->s->name);
        return 0;
    }
    /* "F()" for a macro with only "..." is one empty argument in strict C, and
     * no argument at all in GCC's GNU mode, which is what assembly gets. */
    if (m->variadic && m->nparams == 1 && !total && asm_mode)
        *va_given = 0;
    return 1;
}

static void expand(Macro *m, const Tok *name) {
    Arg *args = NULL;
    int i, va_given = 0, ok = 1;

    if (m->funclike) {
        args = xmalloc((size_t)m->nparams * sizeof *args);
        if (m->nparams)
            memset(args, 0, (size_t)m->nparams * sizeof *args);
        ok = collect_args(m, args, &va_given, name);
    }
    if (ok)
        substitute(m, args, va_given, name);
    if (m->funclike) {
        for (i = 0; i < m->nparams; i++) {
            tv_free(&args[i].raw);
            tv_free(&args[i].expanded);
        }
        free(args);
    }
}

static void builtin_token(Macro *m, Tok *t) {
    StrBuf b = {NULL, 0, 0};
    if (m->builtin == BI_FILE) {
        sb_quoted(&b, file_name());
        t->kind = TK_STR;
    } else {
        char num[24];
        sprintf(num, "%d", t->line + file_line_delta());
        sb_puts(&b, num);
        t->kind = TK_NUM;
    }
    t->s = intern(b.s, b.n);
    t->flags &= (unsigned char)~TF_FILE;
    free(b.s);
}

/* The operand of "defined" is never macro expanded. */
static void defined_operator(Tok *t) {
    Tok n, close;
    int paren = 0, value = 0;

    next_raw(&n);
    if (is_punct(&n, "(")) {
        paren = 1;
        next_raw(&n);
    }
    if (n.kind != TK_IDENT) {
        error_at(t->line, "operator \"defined\" requires an identifier", NULL);
    } else {
        value = n.s->macro != NULL;
        if (paren) {
            next_raw(&close);
            if (!is_punct(&close, ")"))
                error_at(t->line, "missing ')' after \"defined\"", NULL);
        }
    }
    t->kind = TK_NUM;
    t->s = intern_cstr(value ? "1" : "0");
}

void next_expanded(Tok *t) {
    for (;;) {
        Macro *m;
        next_raw(t);
        if (t->kind != TK_IDENT)
            return;
        if (if_mode && strcmp(t->s->name, "defined") == 0) {
            defined_operator(t);
            return;
        }
        m = t->s->macro;
        if (!m || (t->flags & TF_NOEXPAND))
            return;
        if (m->disabled) {
            t->flags |= TF_NOEXPAND;
            return;
        }
        if (m->builtin) {
            builtin_token(m, t);
            return;
        }
        if (m->funclike && !peek_lparen())
            return;
        expand(m, t);
    }
}

void macro_builtin(const char *name, int builtin) {
    Macro *m = xmalloc(sizeof *m);
    memset(m, 0, sizeof *m);
    m->builtin = builtin;
    intern_cstr(name)->macro = m;
}

static int param_index(const Macro *m, const Tok *t) {
    int i;
    if (t->kind == TK_IDENT)
        for (i = 0; i < m->nparams; i++)
            if (m->params[i] == t->s)
                return i;
    return -1;
}

static int same_macro(const Macro *a, const Macro *b) {
    int i;
    if (a->builtin || a->funclike != b->funclike || a->variadic != b->variadic ||
        a->nparams != b->nparams || a->nbody != b->nbody)
        return 0;
    for (i = 0; i < a->nparams; i++)
        if (a->params[i] != b->params[i])
            return 0;
    for (i = 0; i < a->nbody; i++)
        if (a->body[i].s != b->body[i].s ||
            (i && (a->body[i].flags & TF_SPACE) != (b->body[i].flags & TF_SPACE)))
            return 0;
    return 1;
}

/* line: the tokens following "#define". */
void macro_define(TokVec *line, int lineno) {
    Macro *m;
    Sym *name;
    Sym *va = intern_cstr("__VA_ARGS__");
    int i = 1, j, cap = 0;

    if (!line->n || line->v[0].kind != TK_IDENT) {
        error_at(lineno, "macro names must be identifiers", NULL);
        return;
    }
    name = line->v[0].s;
    if (strcmp(name->name, "defined") == 0 || name == va) {
        error_at(lineno, "this cannot be used as a macro name:", name->name);
        return;
    }
    m = xmalloc(sizeof *m);
    memset(m, 0, sizeof *m);
    if (line->n > 1 && is_punct(&line->v[1], "(") && !(line->v[1].flags & TF_SPACE)) {
        m->funclike = 1;
        i = 2;
        if (i < line->n && is_punct(&line->v[i], ")")) {
            i++;
        } else {
            for (;;) {
                Sym *param = NULL;
                if (i < line->n && line->v[i].kind == TK_IDENT) {
                    param = line->v[i++].s;
                    if (param == va)
                        error_at(lineno, "__VA_ARGS__ cannot be a parameter name", NULL);
                    if (i < line->n && is_punct(&line->v[i], "...")) { /* GNU "name..." */
                        m->variadic = 1;
                        i++;
                    }
                } else if (i < line->n && is_punct(&line->v[i], "...")) {
                    param = va;
                    m->variadic = 1;
                    i++;
                } else {
                    error_at(lineno, "expected parameter name in macro", name->name);
                    goto fail;
                }
                for (j = 0; j < m->nparams; j++)
                    if (m->params[j] == param) {
                        error_at(lineno, "duplicate macro parameter", param->name);
                        goto fail;
                    }
                if (m->nparams == cap) {
                    if (cap >= 4096) {
                        error_at(lineno, "too many macro parameters in", name->name);
                        goto fail;
                    }
                    cap = cap ? cap * 2 : 4;
                    m->params = xrealloc(m->params, (size_t)cap * sizeof *m->params);
                }
                m->params[m->nparams++] = param;
                if (i < line->n && is_punct(&line->v[i], ")")) {
                    i++;
                    break;
                }
                if (m->variadic || i >= line->n || !is_punct(&line->v[i], ",")) {
                    error_at(lineno, "expected ',' or ')' in parameter list of", name->name);
                    goto fail;
                }
                i++;
            }
        }
    } else if (line->n > 1 && !(line->v[1].flags & TF_SPACE)) {
        warn_at(lineno, "missing white space after the macro name", name->name);
    }

    m->nbody = line->n - i;
    m->body = xmalloc((size_t)m->nbody * sizeof *m->body);
    m->param_of = xmalloc((size_t)m->nbody * sizeof *m->param_of);
    for (j = 0; j < m->nbody; j++) {
        Tok t = line->v[i + j];
        t.flags &= TF_SPACE;
        if (!j)
            t.flags = 0;
        m->body[j] = t;
        m->param_of[j] = param_index(m, &t);
        if (t.s == va && !(m->variadic && m->params[m->nparams - 1] == va))
            warn_at(lineno, "__VA_ARGS__ can only appear in a variadic macro", NULL);
    }
    for (j = 0; j < m->nbody; j++) {
        if (is_paste(&m->body[j])) {
            if (j == 0 || j == m->nbody - 1) {
                error_at(lineno, "'##' cannot appear at either end of a macro expansion", NULL);
                goto fail;
            }
            if (is_paste(&m->body[j + 1])) {
                error_at(lineno, "consecutive '##' in macro", name->name);
                goto fail;
            }
        }
        if (m->funclike && is_hash(&m->body[j]) &&
            (j + 1 >= m->nbody || m->param_of[j + 1] < 0)) {
            if (!asm_mode) {
                error_at(lineno, "'#' is not followed by a macro parameter", NULL);
                goto fail;
            }
            /* In assembly '#' starts a comment: keep it as an ordinary token. */
            m->body[j].kind = TK_OTHER;
        }
    }

    if (name->macro) {
        if (name->macro->builtin)
            warn_at(lineno, "redefining builtin macro", name->name);
        else if (!same_macro(name->macro, m))
            warn_at(lineno, "macro redefined:", name->name);
    }
    name->macro = m; /* the old one may still be on the context stack */
    return;
fail:
    free(m->params);
    free(m->body);
    free(m->param_of);
    free(m);
}

typedef struct Saved {
    struct Saved *next;
    Sym *name;
    Macro *macro;
} Saved;

static Saved *saved_macros;

int macro_stack_pragma(const Tok *t, int n) {
    int push;
    Sym *name;
    Saved *s, **link;

    if (n != 4 || t[0].kind != TK_IDENT || !is_punct(&t[1], "(") || t[2].kind != TK_STR ||
        t[2].s->name[0] != '"' || !is_punct(&t[3], ")"))
        return 0;
    push = strcmp(t[0].s->name, "push_macro") == 0;
    if (!push && strcmp(t[0].s->name, "pop_macro") != 0)
        return 0;
    name = intern(t[2].s->name + 1, t[2].s->len - 2);
    if (push) {
        s = xmalloc(sizeof *s);
        s->name = name;
        s->macro = name->macro;
        s->next = saved_macros;
        saved_macros = s;
        return 1;
    }
    for (link = &saved_macros; (s = *link) != NULL; link = &s->next)
        if (s->name == name) {
            name->macro = s->macro;
            *link = s->next;
            free(s);
            break;
        }
    return 1;
}

void macro_undef(Sym *name, int lineno) {
    if (name->macro && name->macro->builtin)
        warn_at(lineno, "undefining builtin macro", name->name);
    name->macro = NULL;
}
