/* Translation phases 1-3: trigraphs, line splicing, comments, tokens. */
#include "ncpp.h"

int asm_mode;

static int trigraph(int c) {
    switch (c) {
    case '=': return '#';
    case '(': return '[';
    case '/': return '\\';
    case ')': return ']';
    case '\'': return '^';
    case '<': return '{';
    case '!': return '|';
    case '>': return '}';
    case '-': return '~';
    default: return 0;
    }
}

static int is_hspace(int c) { return c == ' ' || c == '\t' || c == '\f' || c == '\v' || c == '\r'; }

void source_init(Source *src, const char *data, size_t len) {
    char *buf = xmalloc(len + 1);
    size_t i = 0, n = 0, cap = 0;

    memset(src, 0, sizeof *src);
    if (len >= 3 && memcmp(data, "\xef\xbb\xbf", 3) == 0)
        i = 3;
    while (i < len) {
        int c = (unsigned char)data[i++];
        if (c == '\r') { /* CR LF and lone CR both end a line */
            if (i < len && data[i] == '\n')
                continue;
            c = '\n';
        }
        if (c == '\0')
            c = ' ';
        if (!asm_mode && c == '?' && i + 1 < len && data[i] == '?' && trigraph((unsigned char)data[i + 1])) {
            c = trigraph((unsigned char)data[i + 1]);
            i += 2;
        }
        if (c == '\\') {
            size_t j = i;
            while (j < len && is_hspace((unsigned char)data[j]) && data[j] != '\r')
                j++;
            if (j < len && data[j] == '\r')
                j++;
            if (j < len && data[j] == '\n') {
                i = j + 1;
                if (src->nsplice == cap) {
                    cap = cap ? cap * 2 : 16;
                    src->splices = xrealloc(src->splices, cap * sizeof *src->splices);
                }
                src->splices[src->nsplice++] = n;
                continue;
            }
        }
        buf[n++] = (char)c;
    }
    buf[n] = '\0';
    src->buf = buf;
    src->len = n;
    src->line = 1;
    src->bol = 1;
}

void source_free(Source *src) {
    free(src->buf);
    free(src->splices);
    memset(src, 0, sizeof *src);
}

static int is_id_start(int c) {
    return isalpha(c) || c == '_' || c >= 0x80 || (c == '$' && !asm_mode);
}

static int is_id_char(int c) { return is_id_start(c) || isdigit(c); }

/* Longest punctuators first. */
static const char *const puncts[] = {
    "%:%:", "...", "<<=", ">>=", "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||",
    "*=",   "/=",  "%=",  "+=",  "-=", "&=", "^=", "|=", "##", "<:", ":>", "<%", "%>", "%:", "[",
    "]",    "(",   ")",   "{",   "}",  ".",  "&",  "*",  "+",  "-",  "~",  "!",  "/",  "%",  "<",
    ">",    "^",   "|",   "?",   ":",  ";",  "=",  ",",  "#"};

/* Character constant or string literal starting at the quote; 0 if unmatched. */
static size_t quoted_span(const char *s) {
    size_t i = 1;
    while (s[i] && s[i] != '\n') {
        if (s[i] == s[0])
            return i + 1;
        if (s[i] == '\\' && s[i + 1] && s[i + 1] != '\n')
            i++;
        i++;
    }
    return 0;
}

size_t lex_span(const char *s, int *kind) {
    int c = (unsigned char)s[0];
    size_t i, k;

    if (c == '/' && (s[1] == '/' || s[1] == '*')) {
        *kind = TK_EOF;
        return 0;
    }
    if (c == '\'' || c == '"' || (c == 'L' && (s[1] == '\'' || s[1] == '"'))) {
        size_t p = c == 'L';
        size_t n = quoted_span(s + p);
        /* '' is not a character constant */
        if (n && !(s[p] == '\'' && n == 2)) {
            *kind = s[p] == '"' ? TK_STR : TK_CHAR;
            return p + n;
        }
        if (!p) {
            /* Unmatched quote: the rest of the line is one opaque token. */
            *kind = TK_OTHER;
            for (i = 0; s[i] && s[i] != '\n'; i++)
                ;
            return i;
        }
    }
    if (isdigit(c) || (c == '.' && isdigit((unsigned char)s[1]))) {
        for (i = 1;; i++) {
            int d = (unsigned char)s[i];
            if ((d == '+' || d == '-') && strchr("eEpP", s[i - 1]))
                continue;
            if (!is_id_char(d) && d != '.')
                break;
        }
        *kind = TK_NUM;
        return i;
    }
    if (is_id_start(c)) {
        for (i = 1; is_id_char((unsigned char)s[i]); i++)
            ;
        *kind = TK_IDENT;
        return i;
    }
    for (k = 0; k < sizeof puncts / sizeof puncts[0]; k++) {
        const char *p = puncts[k];
        if (p[0] != c)
            continue;
        for (i = 1; p[i] && s[i] == p[i]; i++)
            ;
        if (!p[i]) {
            *kind = TK_PUNCT;
            return i;
        }
    }
    *kind = TK_OTHER;
    return 1;
}

static void sync_line(Source *src) {
    while (src->isplice < src->nsplice && src->splices[src->isplice] <= src->pos) {
        src->line++;
        src->isplice++;
    }
}

/* Skip white space and comments. Returns 1 if anything was skipped. */
static int skip_space(Source *src, int in_directive) {
    int skipped = 0;
    for (;;) {
        const char *s = src->buf + src->pos;
        if (src->pos >= src->len)
            return skipped;
        if (is_hspace((unsigned char)s[0])) {
            src->pos++;
        } else if (s[0] == '\n') {
            if (in_directive)
                return skipped;
            sync_line(src);
            src->pos++;
            src->line++;
            src->bol = 1;
            skipped = 0; /* only indentation counts on a new line */
            continue;
        } else if (s[0] == '/' && s[1] == '/') {
            while (src->pos < src->len && src->buf[src->pos] != '\n')
                src->pos++;
        } else if (s[0] == '/' && s[1] == '*') {
            const char *end = strstr(s + 2, "*/");
            size_t stop = end ? (size_t)(end - src->buf) + 2 : src->len;
            if (!end && !src->unterminated_comment) {
                src->unterminated_comment = 1;
                sync_line(src);
                error_at(src->line, "unterminated comment", NULL);
            }
            for (; src->pos < stop; src->pos++)
                if (src->buf[src->pos] == '\n') {
                    sync_line(src);
                    src->line++;
                }
        } else {
            return skipped;
        }
        skipped = 1;
    }
}

void lex_token(Source *src, Tok *t, int in_directive) {
    int space = skip_space(src, in_directive);
    int kind;
    size_t n;

    sync_line(src);
    t->line = src->line;
    t->flags = (unsigned char)(TF_FILE | (space ? TF_SPACE : 0) | (src->bol ? TF_BOL : 0));
    if (src->pos >= src->len || src->buf[src->pos] == '\n') {
        t->kind = (unsigned char)(in_directive ? TK_EOL : TK_EOF);
        t->s = intern("", 0);
        return;
    }
    n = lex_span(src->buf + src->pos, &kind);
    t->kind = (unsigned char)kind;
    t->s = intern(src->buf + src->pos, n);
    src->pos += n;
    src->bol = 0;
}

int lex_header_name(Source *src, StrBuf *name, int *angled) {
    const char *s, *end;
    int close;

    skip_space(src, 1);
    s = src->buf + src->pos;
    if (*s != '<' && *s != '"')
        return 0;
    close = *s == '<' ? '>' : '"';
    for (end = s + 1; *end && *end != '\n' && *end != close; end++)
        ;
    if (*end != close)
        return 0;
    *angled = close == '>';
    sb_add(name, s + 1, (size_t)(end - s - 1));
    src->pos = (size_t)(end - src->buf) + 1;
    return 1;
}
