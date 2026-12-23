/* #if expressions: intmax_t / uintmax_t arithmetic (C99 6.10.1), done in
 * uint64_t so that no operation can be undefined on the host. */
#include "ncpp.h"

typedef struct Val {
    uint64_t v;
    int u; /* unsigned type */
} Val;

typedef struct Parser {
    const Tok *t;
    int n, pos;
    int line;
    int failed;
    int depth;
} Parser;

#define MAX_DEPTH 256
#define SIGN ((uint64_t)1 << 63)

static void fail(Parser *p, const char *msg, const char *arg) {
    if (!p->failed)
        error_at(p->line, msg, arg);
    p->failed = 1;
    p->pos = p->n;
}

static Val mkval(uint64_t v, int u) {
    Val r;
    r.v = v;
    r.u = u;
    return r;
}

static int digit_value(int c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z')
        return c - 'A' + 10;
    return 99;
}

static Val number(Parser *p, const char *s) {
    const char *q = s;
    uint64_t v = 0;
    int base = 10, overflow = 0, u = 0, l = 0, digits = 0;

    if (q[0] == '0' && (q[1] == 'x' || q[1] == 'X')) {
        base = 16;
        q += 2;
    } else if (q[0] == '0') {
        base = 8;
    }
    for (; digit_value((unsigned char)*q) < base; q++, digits++) {
        uint64_t d = (uint64_t)digit_value((unsigned char)*q);
        if (v > (UINT64_MAX - d) / (uint64_t)base)
            overflow = 1;
        v = v * (uint64_t)base + d;
    }
    for (; *q; q++) {
        if ((*q == 'u' || *q == 'U') && !u) {
            u = 1;
        } else if ((*q == 'l' || *q == 'L') && !l) {
            l = 1;
            if (q[1] == q[0])
                q++;
        } else {
            digits = 0;
            break;
        }
    }
    if (!digits) {
        fail(p, "invalid integer constant in #if:", s);
        return mkval(0, 0);
    }
    if (overflow)
        warn_at(p->line, "integer constant is too large:", s);
    if (v & SIGN)
        u = 1;
    return mkval(v, u);
}

/* One (possibly escaped) character of a character constant. */
static uint32_t char_element(const char **pp, int wide) {
    const unsigned char *s = (const unsigned char *)*pp;
    uint32_t c = *s++;

    if (c == '\\') {
        c = *s++;
        switch (c) {
        case 'a': c = 7; break;
        case 'b': c = 8; break;
        case 't': c = 9; break;
        case 'n': c = 10; break;
        case 'v': c = 11; break;
        case 'f': c = 12; break;
        case 'r': c = 13; break;
        case 'e': c = 27; break;
        case 'x':
            for (c = 0; isxdigit(*s); s++)
                c = c * 16 + (uint32_t)digit_value(*s);
            break;
        case 'u':
        case 'U': {
            int k, n = c == 'u' ? 4 : 8;
            for (c = 0, k = 0; k < n && isxdigit(*s); k++, s++)
                c = c * 16 + (uint32_t)digit_value(*s);
            break;
        }
        default:
            if (c >= '0' && c <= '7') {
                int k;
                c -= '0';
                for (k = 0; k < 2 && *s >= '0' && *s <= '7'; k++)
                    c = c * 8 + (uint32_t)(*s++ - '0');
            }
            break;
        }
    } else if (wide && c >= 0xc0) { /* UTF-8 source character */
        int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1;
        c &= 0x3fu >> more;
        for (; more && (*s & 0xc0) == 0x80; more--)
            c = (c << 6) | (*s++ & 0x3fu);
    }
    *pp = (const char *)s;
    return c;
}

static Val sext32(uint32_t v) {
    return mkval((v & 0x80000000u) ? (uint64_t)v | 0xffffffff00000000u : v, 0);
}

static Val char_constant(const char *s) {
    int wide = *s == 'L';
    const char *p = s + wide + 1, *end = s + strlen(s) - 1;
    uint32_t v = 0, c = 0;
    int n = 0;

    while (p < end) {
        c = char_element(&p, wide);
        v = (v << 8) | (c & 0xff);
        n++;
    }
    if (wide)
        return sext32(c); /* wchar_t is int */
    if (n == 1)
        return mkval(c & 0xff, 1); /* char is unsigned; GCC types it so */
    return sext32(v);
}

static const Tok *peek(Parser *p) { return p->pos < p->n ? &p->t[p->pos] : NULL; }

static int accept(Parser *p, const char *op) {
    const Tok *t = peek(p);
    if (t && is_punct(t, op)) {
        p->pos++;
        return 1;
    }
    return 0;
}

static Val comma_expr(Parser *p, int live);
static Val conditional(Parser *p, int live);

static Val unary(Parser *p, int live) {
    const Tok *t = peek(p);
    Val r = mkval(0, 0);

    if (!t) {
        fail(p, "expected value in expression", NULL);
        return r;
    }
    if (++p->depth > MAX_DEPTH) {
        fail(p, "expression is too complex", NULL);
        return r;
    }
    p->pos++;
    if (t->kind == TK_NUM) {
        r = number(p, t->s->name);
    } else if (t->kind == TK_CHAR) {
        r = char_constant(t->s->name);
    } else if (t->kind == TK_IDENT) {
        r = mkval(0, 0); /* identifiers left after expansion are 0 */
    } else if (is_punct(t, "(")) {
        r = comma_expr(p, live);
        if (!accept(p, ")"))
            fail(p, "missing ')' in expression", NULL);
    } else if (is_punct(t, "+")) {
        r = unary(p, live);
    } else if (is_punct(t, "-")) {
        r = unary(p, live);
        r.v = 0 - r.v;
    } else if (is_punct(t, "~")) {
        r = unary(p, live);
        r.v = ~r.v;
    } else if (is_punct(t, "!")) {
        r = unary(p, live);
        r = mkval(!r.v, 0);
    } else {
        fail(p, "token is not valid in preprocessor expressions:", t->s->name);
    }
    p->depth--;
    return r;
}

typedef struct BinOp {
    const char *name;
    int prec;
} BinOp;

enum { OP_MUL, OP_DIV, OP_MOD, OP_ADD, OP_SUB, OP_SHL, OP_SHR, OP_LT, OP_GT, OP_LE, OP_GE,
       OP_EQ, OP_NE, OP_AND, OP_XOR, OP_OR, OP_LAND, OP_LOR, OP_COUNT };

static const BinOp binops[OP_COUNT] = {
    {"*", 10}, {"/", 10}, {"%", 10}, {"+", 9},  {"-", 9},  {"<<", 8}, {">>", 8},
    {"<", 7},  {">", 7},  {"<=", 7}, {">=", 7}, {"==", 6}, {"!=", 6}, {"&", 5},
    {"^", 4},  {"|", 3},  {"&&", 2}, {"||", 1}};

static int less(Val a, Val b, int u) {
    return u ? a.v < b.v : (a.v ^ SIGN) < (b.v ^ SIGN);
}

static uint64_t shift(Val a, uint64_t count, int left) {
    int neg = !a.u && (a.v & SIGN);
    if (left)
        return count >= 64 ? 0 : a.v << count;
    if (count >= 64)
        return neg ? UINT64_MAX : 0;
    return neg ? ~(~a.v >> count) : a.v >> count;
}

static Val apply(Parser *p, int op, Val a, Val b, int live) {
    int u = a.u || b.u;

    switch (op) {
    case OP_MUL: return mkval(a.v * b.v, u);
    case OP_DIV:
    case OP_MOD: {
        int na = !u && (a.v & SIGN), nb = !u && (b.v & SIGN);
        uint64_t x = na ? 0 - a.v : a.v, y = nb ? 0 - b.v : b.v, r;
        if (!y) {
            if (live)
                fail(p, "division by zero in #if", NULL);
            return mkval(0, u);
        }
        r = op == OP_DIV ? x / y : x % y;
        if (op == OP_DIV ? na != nb : na)
            r = 0 - r;
        return mkval(r, u);
    }
    case OP_ADD: return mkval(a.v + b.v, u);
    case OP_SUB: return mkval(a.v - b.v, u);
    case OP_SHL:
    case OP_SHR: {
        int left = op == OP_SHL;
        uint64_t count = b.v;
        if (!b.u && (b.v & SIGN)) { /* negative count shifts the other way */
            left = !left;
            count = 0 - b.v;
        }
        return mkval(shift(a, count, left), a.u);
    }
    case OP_LT: return mkval(less(a, b, u), 0);
    case OP_GT: return mkval(less(b, a, u), 0);
    case OP_LE: return mkval(!less(b, a, u), 0);
    case OP_GE: return mkval(!less(a, b, u), 0);
    case OP_EQ: return mkval(a.v == b.v, 0);
    case OP_NE: return mkval(a.v != b.v, 0);
    case OP_AND: return mkval(a.v & b.v, u);
    case OP_XOR: return mkval(a.v ^ b.v, u);
    case OP_OR: return mkval(a.v | b.v, u);
    case OP_LAND: return mkval(a.v && b.v, 0);
    default: return mkval(a.v || b.v, 0);
    }
}

static Val binary(Parser *p, int min_prec, int live) {
    Val a = unary(p, live);
    for (;;) {
        const Tok *t = peek(p);
        int op, sub = live;
        Val b;
        if (!t || t->kind != TK_PUNCT)
            return a;
        for (op = 0; op < OP_COUNT; op++)
            if (strcmp(t->s->name, binops[op].name) == 0)
                break;
        if (op == OP_COUNT || binops[op].prec < min_prec)
            return a;
        p->pos++;
        if ((op == OP_LAND && !a.v) || (op == OP_LOR && a.v))
            sub = 0;
        b = binary(p, binops[op].prec + 1, sub);
        a = apply(p, op, a, b, live);
    }
}

static Val conditional(Parser *p, int live) {
    Val c = binary(p, 1, live), a, b;
    if (!accept(p, "?"))
        return c;
    if (++p->depth > MAX_DEPTH) {
        fail(p, "expression is too complex", NULL);
        return c;
    }
    a = comma_expr(p, live && c.v);
    if (!accept(p, ":")) {
        fail(p, "':' expected in conditional expression", NULL);
        return c;
    }
    b = conditional(p, live && !c.v);
    p->depth--;
    return mkval(c.v ? a.v : b.v, a.u || b.u);
}

static Val comma_expr(Parser *p, int live) {
    Val v = conditional(p, live);
    while (accept(p, ","))
        v = conditional(p, live);
    return v;
}

int eval_condition(TokVec *line, int lineno) {
    TokVec ex = {NULL, 0, 0};
    Parser p;
    Val v;
    int saved = if_mode;

    if (!line->n) {
        error_at(lineno, "#if with no expression", NULL);
        return 0;
    }
    if_mode = 1;
    expand_list(line->v, line->n, &ex);
    if_mode = saved;

    memset(&p, 0, sizeof p);
    p.t = ex.v;
    p.n = ex.n;
    p.line = lineno;
    v = comma_expr(&p, 1);
    if (!p.failed && p.pos < p.n)
        fail(&p, "missing binary operator before token", p.t[p.pos].s->name);
    tv_free(&ex);
    return !p.failed && v.v != 0;
}
