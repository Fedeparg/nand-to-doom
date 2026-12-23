/* Lexer: preprocessed C text to tokens. Understands "# line" markers. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ncc1.h"

struct token tok;
static struct token ahead;
static int have_ahead;

static const unsigned char *src;        /* NUL-terminated */
static const unsigned char *src_end;
static int cur_file;
static uint32_t cur_line;

static const struct {
    const char *text;
    int kw;
} keywords[] = {
    {"auto", K_AUTO}, {"break", K_BREAK}, {"case", K_CASE}, {"char", K_CHAR},
    {"const", K_CONST}, {"continue", K_CONTINUE}, {"default", K_DEFAULT}, {"do", K_DO},
    {"double", K_DOUBLE}, {"else", K_ELSE}, {"enum", K_ENUM}, {"extern", K_EXTERN},
    {"float", K_FLOAT}, {"for", K_FOR}, {"goto", K_GOTO}, {"if", K_IF}, {"inline", K_INLINE},
    {"int", K_INT}, {"long", K_LONG}, {"register", K_REGISTER}, {"restrict", K_RESTRICT},
    {"return", K_RETURN}, {"short", K_SHORT}, {"signed", K_SIGNED}, {"sizeof", K_SIZEOF},
    {"static", K_STATIC}, {"struct", K_STRUCT}, {"switch", K_SWITCH}, {"typedef", K_TYPEDEF},
    {"union", K_UNION}, {"unsigned", K_UNSIGNED}, {"void", K_VOID}, {"volatile", K_VOLATILE},
    {"while", K_WHILE}, {"_Bool", K_BOOL}, {"_Complex", K_COMPLEX},
    {"_Static_assert", K_STATIC_ASSERT}, {"_Noreturn", K_NORETURN}, {"_Alignof", K_ALIGNOF},
    {"_Generic", K_GENERIC}, {"_Alignas", K_ALIGNAS},
    /* accepted GNU spellings */
    {"__const", K_CONST}, {"__const__", K_CONST}, {"__inline", K_INLINE},
    {"__inline__", K_INLINE}, {"__restrict", K_RESTRICT}, {"__restrict__", K_RESTRICT},
    {"__signed", K_SIGNED}, {"__signed__", K_SIGNED}, {"__volatile", K_VOLATILE},
    {"__volatile__", K_VOLATILE}, {"__attribute__", K_ATTRIBUTE}, {"__attribute", K_ATTRIBUTE},
    {"__extension__", K_EXTENSION}, {"asm", K_ASM}, {"__asm", K_ASM}, {"__asm__", K_ASM},
    {"typeof", K_TYPEOF}, {"__typeof", K_TYPEOF}, {"__typeof__", K_TYPEOF},
    {"__alignof__", K_ALIGNOF}, {"__alignof", K_ALIGNOF}, {"__label__", K_LABEL},
    {"__complex__", K_COMPLEX}, {"__complex", K_COMPLEX}, {"__real__", K_REAL},
    {"__real", K_REAL}, {"__imag__", K_IMAG}, {"__imag", K_IMAG},
    {"__builtin_va_list", K_VA_LIST}, {"__builtin_va_start", K_VA_START},
    {"__builtin_va_arg", K_VA_ARG}, {"__builtin_va_end", K_VA_END},
    {"__builtin_va_copy", K_VA_COPY}, {"__builtin_offsetof", K_OFFSETOF},
    {"__builtin_types_compatible_p", K_TYPES_COMPATIBLE},
    {"__builtin_choose_expr", K_CHOOSE_EXPR}
};

/* Character classes, independent of the host's ctype. */
enum { C_ID = 1, C_DIGIT = 2, C_SPACE = 4, C_HEX = 8 };
static unsigned char cclass[256];

static void init_tables(void)
{
    int c;
    size_t i;

    for (c = 'a'; c <= 'z'; c++)
        cclass[c] = C_ID;
    for (c = 'A'; c <= 'Z'; c++)
        cclass[c] = C_ID;
    for (c = 128; c < 256; c++)
        cclass[c] = C_ID;
    cclass['_'] = cclass['$'] = C_ID;
    for (c = '0'; c <= '9'; c++)
        cclass[c] = C_DIGIT | C_HEX;
    for (c = 'a'; c <= 'f'; c++)
        cclass[c] |= C_HEX;
    for (c = 'A'; c <= 'F'; c++)
        cclass[c] |= C_HEX;
    cclass[' '] = cclass['\t'] = cclass['\f'] = cclass['\v'] = cclass['\r'] = C_SPACE;
    for (i = 0; i < sizeof keywords / sizeof keywords[0]; i++)
        intern_s(keywords[i].text)->kw = keywords[i].kw;
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return c - 'A' + 10;
}

void lex_open(const char *path)
{
    FILE *f = strcmp(path, "-") == 0 ? stdin : fopen(path, "rb");
    struct buf b;
    size_t n;

    if (!f)
        fatal("cannot open %s", path);
    b.p = NULL;
    b.len = b.cap = 0;
    do {
        buf_need(&b, 32768);
        n = fread(b.p + b.len, 1, 32768, f);
        b.len += n;
    } while (n > 0);
    if (f != stdin)
        fclose(f);
    src_end = b.p + b.len;
    buf_putc(&b, 0);
    src = b.p;
    src_end = src + b.len - 1;
    file_index("<none>");               /* index 0 is never a real location */
    cur_file = file_index(strcmp(path, "-") == 0 ? "<stdin>" : path);
    cur_line = 1;
    init_tables();
    next();
}

static loc_t here(void)
{
    return MKLOC(cur_file, cur_line);
}

/* #pragma pack: () (N) (push) (push, N) (pop), with an optional name after push or pop. */
int pack_align;                 /* most alignment a member gets, 0: no limit */

static const unsigned char *blanks(const unsigned char *p)
{
    while (*p == ' ' || *p == '\t')
        p++;
    return p;
}

static void pragma_pack(const unsigned char *p)
{
    static struct { int align; char name[32]; } stack[64];
    static int depth;
    char word[2][32];
    int nwords = 0, value = -1, bad = 0, k;

    p = blanks(p);
    if (*p++ != '(')
        bad = 1;
    for (p = blanks(p); !bad && *p != ')'; p = blanks(p)) {
        if (*p >= '0' && *p <= '9' && value < 0) {
            for (value = 0; *p >= '0' && *p <= '9'; p++)
                value = value < 1000 ? value * 10 + (*p - '0') : value;
        } else if ((isalpha(*p) || *p == '_') && nwords < 2 && value < 0) {
            for (k = 0; isalnum(*p) || *p == '_'; p++)
                if (k < 31)
                    word[nwords][k++] = (char)*p;
            word[nwords++][k] = 0;
        } else {
            bad = 1;
        }
        p = blanks(p);
        if (*p == ',')
            p++;
        else if (*p != ')')
            bad = 1;
    }
    if (bad || (value > 0 && (value > 16 || (value & (value - 1))))) {
        warn_at(here(), "malformed #pragma pack ignored");
    } else if (nwords == 0) {
        pack_align = value < 0 ? 0 : value;
    } else if (strcmp(word[0], "push") == 0) {
        if (depth == 64)
            fatal_at(here(), "too many nested #pragma pack(push)");
        stack[depth].align = pack_align;
        strcpy(stack[depth++].name, nwords > 1 ? word[1] : "");
        if (value >= 0)
            pack_align = value;
    } else if (strcmp(word[0], "pop") == 0 && value < 0) {
        k = depth - 1;
        while (nwords > 1 && k >= 0 && strcmp(stack[k].name, word[1]) != 0)
            k--;
        if (k < 0) {
            warn_at(here(), "#pragma pack(pop) without a matching push");
        } else {
            depth = k;
            pack_align = stack[k].align;
        }
    } else {
        warn_at(here(), "malformed #pragma pack ignored");
    }
}

/* At a '#' that starts a line: # 12 "file" ..., #line, #pragma. */
static void directive(void)
{
    const unsigned char *p = src + 1;
    uint32_t line = 0;
    int digits = 0;

    while (*p == ' ' || *p == '\t')
        p++;
    if (strncmp((const char *)p, "pragma", 6) == 0) {
        p = blanks(p + 6);
        if (strncmp((const char *)p, "pack", 4) == 0 && !isalnum(p[4]) && p[4] != '_')
            pragma_pack(p + 4);
    }
    if (strncmp((const char *)p, "line", 4) == 0) {
        p += 4;
        while (*p == ' ' || *p == '\t')
            p++;
    }
    while (*p >= '0' && *p <= '9') {
        line = line * 10 + (uint32_t)(*p++ - '0');
        digits = 1;
    }
    if (digits) {
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '"') {
            struct buf b;
            b.p = NULL;
            b.len = b.cap = 0;
            for (p++; *p && *p != '"' && *p != '\n'; p++) {
                if (*p == '\\' && p[1] && p[1] != '\n')
                    p++;
                buf_putc(&b, *p);
            }
            buf_putc(&b, 0);
            cur_file = file_index((const char *)b.p);
            free(b.p);
        }
        cur_line = line - 1;            /* the newline adds one */
    }
    while (*p && *p != '\n')
        p++;
    src = p;
}

static void skip_space(void)
{
    static int bol = 1;

    for (;;) {
        int c = *src;
        if (c == '\n') {
            cur_line++;
            src++;
            bol = 1;
        } else if (cclass[c] & C_SPACE) {
            src++;
        } else if (c == '#' && bol) {
            directive();
        } else if (c == '/' && src[1] == '*') {
            loc_t start = here();
            src += 2;
            while (!(*src == '*' && src[1] == '/')) {
                if (src >= src_end)
                    fatal_at(start, "unterminated comment");
                if (*src == '\n')
                    cur_line++;
                src++;
            }
            src += 2;
        } else if (c == '/' && src[1] == '/') {
            while (*src && *src != '\n')
                src++;
        } else if (c == 0 && src < src_end) {
            src++;                      /* stray NUL */
        } else {
            break;
        }
    }
    bol = 0;
}

/* ---- numbers ---------------------------------------------------------- */

static void number(struct token *t)
{
    size_t k;
    const unsigned char *p = src;
    int is_hex = p[0] == '0' && (p[1] == 'x' || p[1] == 'X');
    int is_float = 0;
    size_t len;
    char *text;

    for (;;) {
        int c = *p;
        if ((c == '+' || c == '-') && p > src) {
            int e = p[-1];
            if (!((e == 'e' || e == 'E') && !is_hex) && !(e == 'p' || e == 'P'))
                break;
        } else if (c == '.') {
            is_float = 1;
        } else if (!(cclass[c] & (C_ID | C_DIGIT))) {
            break;
        } else if (is_hex ? (c == 'p' || c == 'P') : (c == 'e' || c == 'E')) {
            is_float = 1;
        }
        p++;
    }
    len = (size_t)(p - src);
    text = arena_alloc(&fnmem, len + 1);
    memcpy(text, src, len);
    src = p;
    t->imag = 0;
    for (k = 0; k < len; k++)           /* GNU imaginary suffix, before or after the others */
        if (text[k] == 'i' || text[k] == 'j') {
            t->imag = 1;
            memmove(text + k, text + k + 1, len - k);
            len--;
            break;
        }

    if (is_float) {
        int ok, f = FP64;
        t->kind = T_FLTCON;
        t->type = ty_double;
        if (text[len - 1] == 'f' || text[len - 1] == 'F') {
            f = FP32;
            t->type = ty_float;
            text[len - 1] = 0;
        } else if (text[len - 1] == 'l' || text[len - 1] == 'L') {
            t->type = ty_ldouble;
            text[len - 1] = 0;
        }
        t->val = fp_parse(f, text, &ok);
        if (!ok)
            error_at(t->loc, "invalid floating constant '%s'", text);
    } else {
        const char *s = text;
        unsigned base = 10;
        uint64_t v = 0;
        int big = 0, uns = 0, lng = 0;
        if (is_hex) {
            base = 16;
            s += 2;
        } else if (s[0] == '0' && (s[1] == 'b' || s[1] == 'B')) {
            base = 2;
            s += 2;
        } else if (s[0] == '0') {
            base = 8;
        }
        if (base != 10 && base != 8 && !(cclass[(unsigned char)*s] & C_HEX))
            error_at(t->loc, "invalid integer constant '%s'", text);
        while (cclass[(unsigned char)*s] & (base == 16 ? C_HEX : C_DIGIT)) {
            unsigned d = (unsigned)hexval(*s);
            if (d >= base)
                break;
            if (v > (~(uint64_t)0 - d) / base)
                big = 1;
            v = v * base + d;
            s++;
        }
        if (big)
            warn_at(t->loc, "integer constant is too large");
        for (; *s; s++) {
            if ((*s == 'u' || *s == 'U') && !uns) {
                uns = 1;
            } else if ((*s == 'l' || *s == 'L') && !lng) {
                lng = 1;
                if (s[1] == *s) {
                    lng = 2;
                    s++;
                }
            } else {
                error_at(t->loc, "invalid constant '%s'", text);
                break;
            }
        }
        t->kind = T_INTCON;
        t->val = v;
        /* C99 6.4.4.1p5, with 32-bit int and long */
        if (v <= 0x7fffffffu && lng < 2)
            t->type = uns ? (lng ? ty_ulong : ty_uint) : (lng ? ty_long : ty_int);
        else if (v <= 0xffffffffu && lng < 2 && (uns || base != 10))
            t->type = lng ? ty_ulong : ty_uint;
        else if (v <= 0x7fffffffffffffffu && !uns)
            t->type = ty_llong;
        else
            t->type = ty_ullong;
    }
}

/* ---- characters and strings ------------------------------------------- */

static uint32_t utf8(const unsigned char **pp)
{
    const unsigned char *p = *pp;
    uint32_t c = *p++;
    int n = 0;

    if (c >= 0xf0 && c < 0xf8) {
        n = 3;
        c &= 7;
    } else if (c >= 0xe0 && c < 0xf0) {
        n = 2;
        c &= 15;
    } else if (c >= 0xc0 && c < 0xe0) {
        n = 1;
        c &= 31;
    }
    while (n-- > 0 && (*p & 0xc0) == 0x80)
        c = c << 6 | (*p++ & 0x3f);
    *pp = p;
    return c;
}

/* One source character or escape. *ucn is set for \u and \U. */
static uint32_t one_char(int wide, int *ucn)
{
    uint32_t v = 0;
    int c = *src, n;

    *ucn = 0;
    if (c != '\\') {
        if (wide)
            return utf8(&src);
        src++;
        return (uint32_t)c;
    }
    c = *++src;
    src++;
    switch (c) {
    case 'n': return 10;
    case 't': return 9;
    case 'r': return 13;
    case 'a': return 7;
    case 'b': return 8;
    case 'f': return 12;
    case 'v': return 11;
    case 'e': return 27;
    case '\\': case '\'': case '"': case '?':
        return (uint32_t)c;
    case 'x':
        if (!(cclass[*src] & C_HEX))
            error_at(here(), "\\x without hexadecimal digits");
        while (cclass[*src] & C_HEX)
            v = v << 4 | (uint32_t)hexval(*src++);
        return wide ? v : v & 0xff;
    case 'u': case 'U':
        for (n = c == 'u' ? 4 : 8; n > 0; n--) {
            if (!(cclass[*src] & C_HEX)) {
                error_at(here(), "incomplete universal character name");
                break;
            }
            v = v << 4 | (uint32_t)hexval(*src++);
        }
        *ucn = 1;
        return v;
    default:
        if (c >= '0' && c <= '7') {
            v = (uint32_t)(c - '0');
            for (n = 0; n < 2 && *src >= '0' && *src <= '7'; n++)
                v = v << 3 | (uint32_t)(*src++ - '0');
            return wide ? v : v & 0xff;
        }
        warn_at(here(), "unknown escape sequence");
        return (uint32_t)c;
    }
}

static int put_utf8(uint32_t c, uint32_t *out)
{
    if (c < 0x80) {
        out[0] = c;
        return 1;
    }
    if (c < 0x800) {
        out[0] = 0xc0 | c >> 6;
        out[1] = 0x80 | (c & 63);
        return 2;
    }
    if (c < 0x10000) {
        out[0] = 0xe0 | c >> 12;
        out[1] = 0x80 | (c >> 6 & 63);
        out[2] = 0x80 | (c & 63);
        return 3;
    }
    out[0] = 0xf0 | (c >> 18 & 7);
    out[1] = 0x80 | (c >> 12 & 63);
    out[2] = 0x80 | (c >> 6 & 63);
    out[3] = 0x80 | (c & 63);
    return 4;
}

static void char_constant(struct token *t, int wide)
{
    uint32_t v = 0, c;
    int n = 0, ucn;

    src++;
    while (*src != '\'') {
        if (*src == '\n' || src >= src_end)
            fatal_at(t->loc, "unterminated character constant");
        c = one_char(wide, &ucn);
        if (wide) {
            v = c;
            n++;
        } else {
            uint32_t u[4];
            int i, k = 1;
            u[0] = c;
            if (ucn)
                k = put_utf8(c, u);
            for (i = 0; i < k; i++)
                v = v << 8 | u[i];
            n += k;
        }
    }
    src++;
    if (n == 0)
        error_at(t->loc, "empty character constant");
    if (n > 1)
        warn_at(t->loc, "multi-character constant");
    t->kind = T_INTCON;
    t->imag = 0;
    t->type = ty_int;
    t->val = v & 0x80000000u ? v | 0xffffffff00000000u : v;
}

static void string_literal(struct token *t, int wide)
{
    uint32_t *v = NULL;
    size_t n = 0, cap = 0, i;

    for (;;) {
        const unsigned char *save;
        uint32_t save_line;
        int save_file;
        src++;
        while (*src != '"') {
            uint32_t c;
            int ucn;
            if (*src == '\n' || src >= src_end)
                fatal_at(here(), "unterminated string literal");
            c = one_char(wide, &ucn);
            if (cap - n < 4) {
                cap = cap ? cap * 2 : 64;
                v = xrealloc(v, cap * sizeof *v);
            }
            if (ucn && !wide)
                n += (size_t)put_utf8(c, v + n);
            else
                v[n++] = c;
        }
        src++;
        save = src;
        save_line = cur_line;
        save_file = cur_file;
        skip_space();                   /* adjacent literals are joined */
        if (*src == '"')
            continue;
        if (*src == 'L' && src[1] == '"') {
            src++;
            wide = 1;
            continue;
        }
        src = save;
        cur_line = save_line;
        cur_file = save_file;
        break;
    }
    t->kind = T_STRING;
    t->type = wide ? ty_int : ty_char;
    t->len = (uint32_t)n;
    t->str = arena_alloc(&fnmem, wide ? n * 4 + 4 : n + 1);
    for (i = 0; i < n; i++) {
        if (wide) {
            t->str[4 * i] = (unsigned char)(v[i] & 0xff);
            t->str[4 * i + 1] = (unsigned char)(v[i] >> 8 & 0xff);
            t->str[4 * i + 2] = (unsigned char)(v[i] >> 16 & 0xff);
            t->str[4 * i + 3] = (unsigned char)(v[i] >> 24 & 0xff);
        } else {
            t->str[i] = (unsigned char)(v[i] & 0xff);
        }
    }
    free(v);
}

static void identifier(struct token *t)
{
    const unsigned char *p = src;

    while (cclass[*p] & (C_ID | C_DIGIT))
        p++;
    if (*p == '\\' && (p[1] == 'u' || p[1] == 'U')) {
        struct buf b;
        b.p = NULL;
        b.len = b.cap = 0;
        for (;;) {
            if (cclass[*src] & (C_ID | C_DIGIT)) {
                buf_putc(&b, *src++);
            } else if (*src == '\\' && (src[1] == 'u' || src[1] == 'U')) {
                uint32_t u[4];
                int ucn, i, n;
                n = put_utf8(one_char(0, &ucn), u);
                for (i = 0; i < n; i++)
                    buf_putc(&b, (int)u[i]);
            } else {
                break;
            }
        }
        t->name = intern((const char *)b.p, b.len);
        free(b.p);
    } else {
        t->name = intern((const char *)src, (size_t)(p - src));
        src = p;
    }
    t->kind = t->name->kw ? t->name->kw : T_IDENT;
}

/* ---- tokens ----------------------------------------------------------- */

static int follows(int c, int kind, struct token *t)
{
    if (src[1] != c)
        return 0;
    t->kind = kind;
    src += 2;
    return 1;
}

static void lex(struct token *t)
{
    int c;

    skip_space();
    c = *src;
    t->loc = here();
    t->name = NULL;
    if (c == 0) {
        t->kind = T_EOF;
        return;
    }
    if (cclass[c] & C_ID) {
        if (c == 'L' && src[1] == '"') {
            src++;
            string_literal(t, 1);
        } else if (c == 'L' && src[1] == '\'') {
            src++;
            char_constant(t, 1);
        } else {
            identifier(t);
        }
        return;
    }
    if ((cclass[c] & C_DIGIT) || (c == '.' && (cclass[src[1]] & C_DIGIT))) {
        number(t);
        return;
    }
    switch (c) {
    case '"':
        string_literal(t, 0);
        return;
    case '\'':
        char_constant(t, 0);
        return;
    case '\\':
        if (src[1] == 'u' || src[1] == 'U') {
            identifier(t);
            return;
        }
        break;
    case '-':
        if (follows('>', T_ARROW, t) || follows('-', T_DEC, t) || follows('=', T_SUBEQ, t))
            return;
        break;
    case '+':
        if (follows('+', T_INC, t) || follows('=', T_ADDEQ, t))
            return;
        break;
    case '*':
        if (follows('=', T_MULEQ, t))
            return;
        break;
    case '/':
        if (follows('=', T_DIVEQ, t))
            return;
        break;
    case '%':
        if (follows('=', T_MODEQ, t))
            return;
        if (src[1] == '>' || src[1] == ':') {
            t->kind = src[1] == '>' ? '}' : '#';
            src += 2;
            return;
        }
        break;
    case '^':
        if (follows('=', T_XOREQ, t))
            return;
        break;
    case '!':
        if (follows('=', T_NE, t))
            return;
        break;
    case '=':
        if (follows('=', T_EQ, t))
            return;
        break;
    case '&':
        if (follows('&', T_ANDAND, t) || follows('=', T_ANDEQ, t))
            return;
        break;
    case '|':
        if (follows('|', T_OROR, t) || follows('=', T_OREQ, t))
            return;
        break;
    case '<':
        if (src[1] == '<' && src[2] == '=') {
            t->kind = T_SHLEQ;
            src += 3;
            return;
        }
        if (follows('<', T_SHL, t) || follows('=', T_LE, t) || follows(':', '[', t)
            || follows('%', '{', t))
            return;
        break;
    case '>':
        if (src[1] == '>' && src[2] == '=') {
            t->kind = T_SHREQ;
            src += 3;
            return;
        }
        if (follows('>', T_SHR, t) || follows('=', T_GE, t))
            return;
        break;
    case ':':
        if (follows('>', ']', t))
            return;
        break;
    case '.':
        if (src[1] == '.' && src[2] == '.') {
            t->kind = T_ELLIPSIS;
            src += 3;
            return;
        }
        break;
    case '(': case ')': case '[': case ']': case '{': case '}': case ';': case ',': case '?':
    case '~':
        break;
    default:
        if (c >= 32 && c < 127)
            fatal_at(t->loc, "unexpected character '%c'", c);
        fatal_at(t->loc, "unexpected character 0x%x", (unsigned)c);
    }
    t->kind = c;
    src++;
}

void next(void)
{
    if (have_ahead) {
        tok = ahead;
        have_ahead = 0;
    } else {
        lex(&tok);
    }
}

struct token *peek(void)
{
    if (!have_ahead) {
        lex(&ahead);
        have_ahead = 1;
    }
    return &ahead;
}

const char *tok_text(struct token *t)
{
    static char one[4];
    static const char *const multi[] = {
        "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "...",
        "*=", "/=", "%=", "+=", "-=", "<<=", ">>=", "&=", "^=", "|="
    };

    if (t->name)
        return t->name->text;
    if (t->kind == T_EOF)
        return "end of file";
    if (t->kind == T_INTCON || t->kind == T_FLTCON)
        return "constant";
    if (t->kind == T_STRING)
        return "string literal";
    if (t->kind >= T_ARROW && t->kind < T_KEYWORDS)
        return multi[t->kind - T_ARROW];
    one[0] = (char)t->kind;
    one[1] = 0;
    return one;
}
