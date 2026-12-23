#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "sh.h"

const char *(*parse_alias_lookup)(const char *name);

enum { TK_EOF, TK_NL, TK_WORD, TK_IONUM, TK_SEMI, TK_DSEMI, TK_AMP, TK_PIPE,
       TK_ANDAND, TK_OROR, TK_LPAREN, TK_RPAREN, TK_LESS, TK_GREAT, TK_DGREAT,
       TK_DLESS, TK_DLESSDASH, TK_LESSAND, TK_GREATAND, TK_LESSGREAT, TK_CLOBBER };

struct heredoc {
    struct redir *r;
    char *delim;
    int strip;
};

struct alias_active {
    char *name;
    size_t end;             /* the expansion occupies the text up to here */
};

struct source {
    struct buf text;
    size_t pos;
    int tok;
    int have_tok;
    char *word;             /* of TK_WORD / TK_IONUM */
    int quoted;             /* the word had quoting */
    size_t word_start;
    int status;
    const char *err;
    struct heredoc *here;
    int nhere;
    struct alias_active active[16];
    int nactive;
    int alias_blank;        /* the last alias ended in a blank */
    int depth;
};

int is_name(const char *s)
{
    if (!isalpha((unsigned char)*s) && *s != '_')
        return 0;
    while (isalnum((unsigned char)*s) || *s == '_')
        s++;
    return !*s;
}

int is_assignment(const char *s)
{
    if (!isalpha((unsigned char)*s) && *s != '_')
        return 0;
    while (isalnum((unsigned char)*s) || *s == '_')
        s++;
    return *s == '=';
}

static const char *const reserved[] = { "!", "{", "}", "case", "do", "done", "elif", "else",
                                        "esac", "fi", "for", "if", "in", "then", "until", "while" };

int is_reserved(const char *s)
{
    size_t i;
    for (i = 0; i < sizeof reserved / sizeof *reserved; i++)
        if (!strcmp(s, reserved[i]))
            return 1;
    return 0;
}

static void fail(struct source *s, int status, const char *msg)
{
    if (s->status == PARSE_OK) {
        s->status = status;
        s->err = msg;
    }
}

const char *parse_error(const struct source *s) { return s->err ? s->err : "syntax error"; }

/* ---- lexer ---- */

static int peek_at(struct source *s, size_t i)
{
    return s->pos + i < s->text.n ? (unsigned char)s->text.p[s->pos + i] : 0;
}

/* Copies a quoted or substituted stretch starting at s->pos into w. */
static void scan_quoted(struct source *s, struct buf *w);

static void take(struct source *s, struct buf *w, size_t n)
{
    buf_add(w, s->text.p + s->pos, n);
    s->pos += n;
}

/* At '$': take $( ... ), ${ ... } or $(( ... )) whole. */
static void scan_dollar(struct source *s, struct buf *w)
{
    int c = peek_at(s, 1);

    if (c == '(') {
        const char *start = buf_str(&s->text) + s->pos + 2;
        const char *end = NULL;
        if (peek_at(s, 2) == '(') {         /* arithmetic: balance parentheses */
            const char *p = start;
            int depth = 0;
            for (; *p; p++) {
                if (*p == '(')
                    depth++;
                else if (*p == ')' && --depth == 0) {
                    if (p[1] == ')')
                        end = p + 2;
                    break;
                }
            }
        }
        if (!end)
            end = parse_skip_subst(start);
        if (!end) {
            fail(s, PARSE_MORE, "unterminated $(");
            take(s, w, s->text.n - s->pos);
            return;
        }
        take(s, w, (size_t)(end - (s->text.p + s->pos)));
    } else if (c == '{') {
        take(s, w, 2);
        while (s->pos < s->text.n && peek_at(s, 0) != '}' && s->status == PARSE_OK)
            scan_quoted(s, w);
        if (peek_at(s, 0) == '}')
            take(s, w, 1);
        else
            fail(s, PARSE_MORE, "unterminated ${");
    } else {
        take(s, w, 1);
        if (peek_at(s, 0) == '$')
            take(s, w, 1);
    }
}

static void scan_quoted(struct source *s, struct buf *w)
{
    int c = peek_at(s, 0);

    if (c == '\'') {
        take(s, w, 1);
        while (s->pos < s->text.n && peek_at(s, 0) != '\'')
            take(s, w, 1);
        if (s->pos < s->text.n)
            take(s, w, 1);
        else
            fail(s, PARSE_MORE, "unterminated quote");
        s->quoted = 1;
    } else if (c == '"' || c == '`') {
        take(s, w, 1);
        while (s->pos < s->text.n && peek_at(s, 0) != c && s->status == PARSE_OK) {
            if (peek_at(s, 0) == '\\' && s->pos + 1 < s->text.n)
                take(s, w, 2);
            else if (c == '"' && (peek_at(s, 0) == '$'))
                scan_dollar(s, w);
            else if (c == '"' && peek_at(s, 0) == '`')
                scan_quoted(s, w);
            else
                take(s, w, 1);
        }
        if (peek_at(s, 0) == c)
            take(s, w, 1);
        else
            fail(s, PARSE_MORE, "unterminated quote");
        if (c == '"')
            s->quoted = 1;
    } else if (c == '\\') {
        if (s->pos + 1 < s->text.n)
            take(s, w, 2);
        else {
            take(s, w, 1);
            fail(s, PARSE_MORE, "trailing backslash");
        }
        s->quoted = 1;
    } else if (c == '$') {
        scan_dollar(s, w);
    } else {
        take(s, w, 1);
    }
}

static void read_heredocs(struct source *s)
{
    int i;

    for (i = 0; i < s->nhere; i++) {
        struct heredoc *h = &s->here[i];
        struct buf body = { NULL, 0, 0 };
        int closed = 0;

        while (s->pos < s->text.n) {
            const char *line = s->text.p + s->pos;
            const char *nl = strchr(line, '\n');
            size_t len = nl ? (size_t)(nl - line) : s->text.n - s->pos;

            s->pos += len + (nl ? 1 : 0);
            if (h->strip)
                while (len && *line == '\t') {
                    line++;
                    len--;
                }
            if (len == strlen(h->delim) && !memcmp(line, h->delim, len)) {
                closed = 1;
                break;
            }
            buf_add(&body, line, len);
            buf_addc(&body, '\n');
        }
        if (!closed)
            fail(s, PARSE_MORE, "unterminated here-document");
        free(h->r->word);
        h->r->word = xstrdup(buf_str(&body));
        buf_free(&body);
        free(h->delim);
    }
    s->nhere = 0;
}

static void lex(struct source *s)
{
    struct buf w = { NULL, 0, 0 };
    int c;

    free(s->word);
    s->word = NULL;
    s->quoted = 0;
    for (;;) {
        c = peek_at(s, 0);
        if (c == ' ' || c == '\t' || c == '\r') {
            s->pos++;
        } else if (c == '\\' && peek_at(s, 1) == '\n') {
            s->pos += 2;
        } else if (c == '#') {
            while (s->pos < s->text.n && peek_at(s, 0) != '\n')
                s->pos++;
        } else {
            break;
        }
    }
    while (s->nactive && s->pos >= s->active[s->nactive - 1].end)
        free(s->active[--s->nactive].name);
    s->word_start = s->pos;
    if (s->pos >= s->text.n) {
        s->tok = TK_EOF;
        if (s->nhere)
            fail(s, PARSE_MORE, "unterminated here-document");
        return;
    }
    s->pos++;
    switch (c) {
    case '\n':
        s->tok = TK_NL;
        if (s->nhere)
            read_heredocs(s);
        return;
    case ';':
        s->tok = TK_SEMI;
        if (peek_at(s, 0) == ';') {
            s->pos++;
            s->tok = TK_DSEMI;
        }
        return;
    case '&':
        s->tok = TK_AMP;
        if (peek_at(s, 0) == '&') {
            s->pos++;
            s->tok = TK_ANDAND;
        }
        return;
    case '|':
        s->tok = TK_PIPE;
        if (peek_at(s, 0) == '|') {
            s->pos++;
            s->tok = TK_OROR;
        }
        return;
    case '(': s->tok = TK_LPAREN; return;
    case ')': s->tok = TK_RPAREN; return;
    case '<':
        s->tok = TK_LESS;
        if (peek_at(s, 0) == '<') {
            s->pos++;
            s->tok = TK_DLESS;
            if (peek_at(s, 0) == '-') {
                s->pos++;
                s->tok = TK_DLESSDASH;
            }
        } else if (peek_at(s, 0) == '&') {
            s->pos++;
            s->tok = TK_LESSAND;
        } else if (peek_at(s, 0) == '>') {
            s->pos++;
            s->tok = TK_LESSGREAT;
        }
        return;
    case '>':
        s->tok = TK_GREAT;
        if (peek_at(s, 0) == '>') {
            s->pos++;
            s->tok = TK_DGREAT;
        } else if (peek_at(s, 0) == '&') {
            s->pos++;
            s->tok = TK_GREATAND;
        } else if (peek_at(s, 0) == '|') {
            s->pos++;
            s->tok = TK_CLOBBER;
        }
        return;
    default:
        break;
    }
    s->pos--;
    while (s->pos < s->text.n && s->status == PARSE_OK) {
        c = peek_at(s, 0);
        if (strchr(" \t\r\n;&|()<>", c))
            break;
        if (c == '\\' && peek_at(s, 1) == '\n') {
            s->pos += 2;
            continue;
        }
        scan_quoted(s, &w);
    }
    s->word = xstrdup(buf_str(&w));
    buf_free(&w);
    s->tok = TK_WORD;
    c = peek_at(s, 0);
    if ((c == '<' || c == '>') && s->word[0] && strspn(s->word, "0123456789") == strlen(s->word))
        s->tok = TK_IONUM;
}

static int tok(struct source *s)
{
    if (!s->have_tok) {
        lex(s);
        s->have_tok = 1;
    }
    return s->tok;
}

static void advance(struct source *s)
{
    tok(s);
    s->have_tok = 0;
}

static int is_word(struct source *s, const char *w)
{
    return tok(s) == TK_WORD && !s->quoted && !strcmp(s->word, w);
}

static void skip_newlines(struct source *s)
{
    while (tok(s) == TK_NL && s->status == PARSE_OK)
        advance(s);
}

static void unexpected(struct source *s)
{
    if (tok(s) == TK_EOF)
        fail(s, PARSE_MORE, "unexpected end of file");
    else
        fail(s, PARSE_ERROR, "syntax error: unexpected token");
}

static void expect_word(struct source *s, const char *w)
{
    if (is_word(s, w))
        advance(s);
    else
        unexpected(s);
}

/* Replaces the current word by the alias it names, if it does. */
static int try_alias(struct source *s)
{
    const char *value;
    struct buf rest = { NULL, 0, 0 };
    size_t end, newlen, i;

    if (!parse_alias_lookup || tok(s) != TK_WORD || s->quoted || s->nactive >= 16)
        return 0;
    for (i = 0; i < (size_t)s->nactive; i++)
        if (!strcmp(s->active[i].name, s->word))
            return 0;
    value = parse_alias_lookup(s->word);
    if (!value)
        return 0;
    end = s->pos;
    newlen = strlen(value);
    buf_puts(&rest, s->text.p + end);
    s->text.n = s->word_start;
    buf_puts(&s->text, value);
    buf_add(&s->text, rest.p ? rest.p : "", rest.n);
    buf_free(&rest);
    for (i = 0; i < (size_t)s->nactive; i++)
        s->active[i].end = s->active[i].end + newlen - (end - s->word_start);
    s->active[s->nactive].name = xstrdup(s->word);
    s->active[s->nactive].end = s->word_start + newlen;
    s->nactive++;
    s->alias_blank = newlen && (value[newlen - 1] == ' ' || value[newlen - 1] == '\t');
    s->pos = s->word_start;
    s->have_tok = 0;
    return 1;
}

/* ---- parser ---- */

static struct node *new_node(int type, struct node *a, struct node *b)
{
    struct node *n = xmalloc(sizeof *n);
    memset(n, 0, sizeof *n);
    n->type = type;
    n->a = a;
    n->b = b;
    return n;
}

void node_free(struct node *n)
{
    struct redir *r;
    struct caseitem *c;

    if (!n)
        return;
    node_free(n->a);
    node_free(n->b);
    node_free(n->c);
    vec_free(&n->words);
    vec_free(&n->assigns);
    while ((r = n->redirs) != NULL) {
        n->redirs = r->next;
        free(r->word);
        free(r);
    }
    while ((c = n->items) != NULL) {
        n->items = c->next;
        vec_free(&c->pats);
        node_free(c->body);
        free(c);
    }
    free(n->name);
    free(n);
}

struct node *node_copy(const struct node *n)
{
    struct node *d;
    struct redir *r, **rp;
    struct caseitem *c, **cp;
    int i;

    if (!n)
        return NULL;
    d = new_node(n->type, node_copy(n->a), node_copy(n->b));
    d->c = node_copy(n->c);
    d->for_in = n->for_in;
    d->name = n->name ? xstrdup(n->name) : NULL;
    for (i = 0; i < n->words.n; i++)
        vec_add(&d->words, xstrdup(n->words.v[i]));
    for (i = 0; i < n->assigns.n; i++)
        vec_add(&d->assigns, xstrdup(n->assigns.v[i]));
    for (rp = &d->redirs, r = n->redirs; r; r = r->next, rp = &(*rp)->next) {
        *rp = xmalloc(sizeof **rp);
        **rp = *r;
        (*rp)->word = xstrdup(r->word);
        (*rp)->next = NULL;
    }
    for (cp = &d->items, c = n->items; c; c = c->next, cp = &(*cp)->next) {
        *cp = xmalloc(sizeof **cp);
        memset(*cp, 0, sizeof **cp);
        for (i = 0; i < c->pats.n; i++)
            vec_add(&(*cp)->pats, xstrdup(c->pats.v[i]));
        (*cp)->body = node_copy(c->body);
    }
    return d;
}

static struct node *and_or(struct source *s);
static struct node *command(struct source *s);

/* Words that end a compound list. */
static int at_list_end(struct source *s)
{
    int t = tok(s);
    if (t == TK_EOF || t == TK_RPAREN || t == TK_DSEMI)
        return 1;
    return is_word(s, "then") || is_word(s, "else") || is_word(s, "elif") || is_word(s, "fi") ||
           is_word(s, "do") || is_word(s, "done") || is_word(s, "esac") || is_word(s, "}");
}

/* A list inside a compound command: newlines separate like ';'. */
static struct node *compound_list(struct source *s, int may_be_empty)
{
    struct node *list = NULL;

    skip_newlines(s);
    while (s->status == PARSE_OK && !at_list_end(s)) {
        struct node *n = and_or(s);
        int t = tok(s);
        if (t == TK_AMP)
            n = new_node(N_BG, n, NULL);
        list = list ? new_node(N_SEQ, list, n) : n;
        if (t != TK_SEMI && t != TK_AMP && t != TK_NL)
            break;
        advance(s);
        skip_newlines(s);
    }
    if (!list && !may_be_empty && s->status == PARSE_OK)
        unexpected(s);
    return list;
}

static int redir_token(int t) { return t >= TK_LESS && t <= TK_CLOBBER; }

static void redirection(struct source *s, struct node *n)
{
    struct redir *r = xmalloc(sizeof *r), **tail;
    int t, fd = -1;

    if (tok(s) == TK_IONUM) {
        fd = atoi(s->word);
        advance(s);
    }
    t = tok(s);
    advance(s);
    memset(r, 0, sizeof *r);
    switch (t) {
    case TK_LESS: r->type = R_IN; break;
    case TK_GREAT: r->type = R_OUT; break;
    case TK_DGREAT: r->type = R_APPEND; break;
    case TK_CLOBBER: r->type = R_CLOBBER; break;
    case TK_LESSAND: r->type = R_DUPIN; break;
    case TK_GREATAND: r->type = R_DUPOUT; break;
    case TK_LESSGREAT: r->type = R_RDWR; break;
    default: r->type = R_HERE; break;
    }
    r->fd = fd >= 0 ? fd : (t == TK_LESS || t == TK_DLESS || t == TK_DLESSDASH ||
                            t == TK_LESSAND || t == TK_LESSGREAT) ? 0 : 1;
    for (tail = &n->redirs; *tail; tail = &(*tail)->next)
        ;
    *tail = r;
    if (tok(s) != TK_WORD && s->tok != TK_IONUM) {
        r->word = xstrdup("");
        unexpected(s);
        return;
    }
    if (r->type == R_HERE) {
        struct buf d = { NULL, 0, 0 };
        const char *p;
        for (p = s->word; *p; p++) {    /* remove quoting from the delimiter */
            if (*p == '\'' || *p == '"')
                continue;
            if (*p == '\\' && p[1])
                p++;
            buf_addc(&d, *p);
        }
        r->quoted = s->quoted;
        r->word = xstrdup("");
        s->here = xrealloc(s->here, (size_t)(s->nhere + 1) * sizeof *s->here);
        s->here[s->nhere].r = r;
        s->here[s->nhere].delim = xstrdup(buf_str(&d));
        s->here[s->nhere].strip = t == TK_DLESSDASH;
        s->nhere++;
        buf_free(&d);
    } else {
        r->word = xstrdup(s->word);
    }
    advance(s);
}

static struct node *if_clause(struct source *s)     /* after "if" or "elif" */
{
    struct node *n = new_node(N_IF, NULL, NULL);

    n->a = compound_list(s, 0);
    expect_word(s, "then");
    n->b = compound_list(s, 0);
    if (is_word(s, "elif")) {
        advance(s);
        n->c = if_clause(s);
        return n;
    }
    if (is_word(s, "else")) {
        advance(s);
        n->c = compound_list(s, 0);
    }
    expect_word(s, "fi");
    return n;
}

static struct node *do_group(struct source *s)
{
    struct node *n;
    expect_word(s, "do");
    n = compound_list(s, 0);
    expect_word(s, "done");
    return n;
}

static struct node *for_clause(struct source *s)
{
    struct node *n = new_node(N_FOR, NULL, NULL);

    if (tok(s) != TK_WORD || !is_name(s->word)) {
        unexpected(s);
        return n;
    }
    n->name = xstrdup(s->word);
    advance(s);
    skip_newlines(s);
    if (is_word(s, "in")) {
        n->for_in = 1;
        advance(s);
        while (tok(s) == TK_WORD || s->tok == TK_IONUM) {
            vec_add(&n->words, xstrdup(s->word));
            advance(s);
        }
        if (tok(s) != TK_SEMI && s->tok != TK_NL) {
            unexpected(s);
            return n;
        }
        advance(s);
    } else if (tok(s) == TK_SEMI) {
        advance(s);
    }
    skip_newlines(s);
    n->b = do_group(s);
    return n;
}

static struct node *case_clause(struct source *s)
{
    struct node *n = new_node(N_CASE, NULL, NULL);
    struct caseitem **tail = &n->items;

    if (tok(s) != TK_WORD) {
        unexpected(s);
        return n;
    }
    n->name = xstrdup(s->word);
    advance(s);
    skip_newlines(s);
    expect_word(s, "in");
    skip_newlines(s);
    while (s->status == PARSE_OK && !is_word(s, "esac")) {
        struct caseitem *c = xmalloc(sizeof *c);
        memset(c, 0, sizeof *c);
        *tail = c;
        tail = &c->next;
        if (tok(s) == TK_LPAREN)
            advance(s);
        for (;;) {
            if (tok(s) != TK_WORD && s->tok != TK_IONUM) {
                unexpected(s);
                return n;
            }
            vec_add(&c->pats, xstrdup(s->word));
            advance(s);
            if (tok(s) != TK_PIPE)
                break;
            advance(s);
        }
        if (tok(s) != TK_RPAREN) {
            unexpected(s);
            return n;
        }
        advance(s);
        c->body = compound_list(s, 1);
        if (tok(s) != TK_DSEMI)
            break;
        advance(s);
        skip_newlines(s);
    }
    expect_word(s, "esac");
    return n;
}

static struct node *compound_command(struct source *s)
{
    struct node *n = NULL;

    if (tok(s) == TK_LPAREN) {
        advance(s);
        n = new_node(N_SUBSHELL, compound_list(s, 0), NULL);
        if (tok(s) == TK_RPAREN)
            advance(s);
        else
            unexpected(s);
    } else if (is_word(s, "{")) {
        advance(s);
        n = new_node(N_GROUP, compound_list(s, 0), NULL);
        expect_word(s, "}");
    } else if (is_word(s, "if")) {
        advance(s);
        n = if_clause(s);
    } else if (is_word(s, "while") || is_word(s, "until")) {
        int type = is_word(s, "while") ? N_WHILE : N_UNTIL;
        advance(s);
        n = new_node(type, compound_list(s, 0), NULL);
        n->b = do_group(s);
    } else if (is_word(s, "for")) {
        advance(s);
        n = for_clause(s);
    } else if (is_word(s, "case")) {
        advance(s);
        n = case_clause(s);
    }
    return n;
}

static struct node *command(struct source *s)
{
    struct node *n, *c;

    while (try_alias(s))
        ;
    c = compound_command(s);
    if (c) {
        /* redirections apply to the whole compound command */
        if (tok(s) == TK_IONUM || redir_token(s->tok)) {
            if (c->type != N_GROUP && c->type != N_SUBSHELL)
                c = new_node(N_GROUP, c, NULL);
            while (s->status == PARSE_OK && (tok(s) == TK_IONUM || redir_token(s->tok)))
                redirection(s, c);
        }
        return c;
    }
    if (tok(s) == TK_WORD && !s->quoted && is_reserved(s->word) && strcmp(s->word, "in")) {
        unexpected(s);
        return new_node(N_CMD, NULL, NULL);
    }
    n = new_node(N_CMD, NULL, NULL);
    while (s->status == PARSE_OK) {
        int t = tok(s);
        if (t == TK_IONUM || redir_token(t)) {
            redirection(s, n);
        } else if (t == TK_WORD) {
            if (!n->words.n && is_assignment(s->word)) {
                vec_add(&n->assigns, xstrdup(s->word));
                advance(s);
                while (try_alias(s))
                    ;
                continue;
            }
            vec_add(&n->words, xstrdup(s->word));
            advance(s);
            if (s->alias_blank && n->words.n >= 1) {
                s->alias_blank = 0;
                while (try_alias(s))
                    ;
            }
        } else if (t == TK_LPAREN && n->words.n == 1 && !n->assigns.n && !n->redirs) {
            struct node *f;
            advance(s);
            if (tok(s) != TK_RPAREN || !is_name(n->words.v[0])) {
                unexpected(s);
                break;
            }
            advance(s);
            skip_newlines(s);
            f = new_node(N_FUNC, command(s), NULL);
            f->name = xstrdup(n->words.v[0]);
            node_free(n);
            return f;
        } else {
            break;
        }
    }
    s->alias_blank = 0;
    if (!n->words.n && !n->assigns.n && !n->redirs && s->status == PARSE_OK)
        unexpected(s);
    return n;
}

static struct node *pipeline(struct source *s)
{
    struct node *n;
    int negate = 0;

    while (try_alias(s))
        ;
    while (is_word(s, "!")) {
        negate = !negate;
        advance(s);
    }
    n = command(s);
    while (s->status == PARSE_OK && tok(s) == TK_PIPE) {
        advance(s);
        skip_newlines(s);
        n = new_node(N_PIPE, n, command(s));
    }
    return negate ? new_node(N_NOT, n, NULL) : n;
}

static struct node *and_or(struct source *s)
{
    struct node *n = pipeline(s);
    while (s->status == PARSE_OK && (tok(s) == TK_ANDAND || s->tok == TK_OROR)) {
        int type = s->tok == TK_ANDAND ? N_AND : N_OR;
        advance(s);
        skip_newlines(s);
        n = new_node(type, n, pipeline(s));
    }
    return n;
}

int parse_command(struct source *s, struct node **out)
{
    struct node *list = NULL;

    *out = NULL;
    s->status = PARSE_OK;
    s->err = NULL;
    if (tok(s) == TK_EOF)
        return s->status == PARSE_OK ? PARSE_EOF : s->status;
    while (s->status == PARSE_OK && tok(s) != TK_NL && s->tok != TK_EOF) {
        struct node *n = and_or(s);
        int t = tok(s);
        if (t == TK_AMP)
            n = new_node(N_BG, n, NULL);
        list = list ? new_node(N_SEQ, list, n) : n;
        if (t == TK_SEMI || t == TK_AMP)
            advance(s);
        else if (t != TK_NL && t != TK_EOF)
            unexpected(s);
    }
    if (s->status == PARSE_OK && s->tok == TK_NL)
        s->have_tok = 0;
    if (s->status == PARSE_OK && s->nhere) {     /* here-document on the last line */
        fail(s, PARSE_MORE, "unterminated here-document");
    }
    if (s->status != PARSE_OK) {
        node_free(list);
        return s->status;
    }
    *out = list;
    return PARSE_OK;
}

struct source *source_new(const char *text)
{
    struct source *s = xmalloc(sizeof *s);
    memset(s, 0, sizeof *s);
    buf_puts(&s->text, text);
    buf_str(&s->text);
    s->status = PARSE_OK;
    return s;
}

void source_free(struct source *s)
{
    int i;
    for (i = 0; i < s->nhere; i++)
        free(s->here[i].delim);
    for (i = 0; i < s->nactive; i++)
        free(s->active[i].name);
    free(s->here);
    free(s->word);
    buf_free(&s->text);
    free(s);
}

const char *parse_skip_subst(const char *p)
{
    static int depth;
    struct source *s;
    struct node *list;
    const char *end = NULL;

    if (depth > 30)
        return NULL;
    depth++;
    s = source_new(p);
    list = compound_list(s, 1);
    if (s->status == PARSE_OK && tok(s) == TK_RPAREN)
        end = p + s->pos;
    node_free(list);
    source_free(s);
    depth--;
    return end;
}
