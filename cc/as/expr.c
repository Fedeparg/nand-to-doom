/* Expression evaluation with GNU as operator precedence. */
#include <ctype.h>

#include "nas.h"

static void skip_ws(const char **p)
{
    while (**p == ' ' || **p == '\t')
        (*p)++;
}

int is_const(const struct value *v)
{
    return !v->add && !v->sub;
}

/* Turn (a - b) into a constant when both are known to be in the same section. */
static void reduce(struct value *v)
{
    if (v->add && v->add->sec == SEC_ABS) {
        v->num = (int64_t)((uint64_t)v->num + (uint64_t)v->add->num);
        v->add = 0;
    }
    if (v->sub && v->sub->sec == SEC_ABS) {
        v->num = (int64_t)((uint64_t)v->num - (uint64_t)v->sub->num);
        v->sub = 0;
    }
    if (v->add && v->sub && v->add->sec >= 0 && v->add->sec == v->sub->sec) {
        v->num += (int64_t)v->add->value - (int64_t)v->sub->value;
        v->add = v->sub = 0;
    }
    if (v->add && v->add == v->sub)
        v->add = v->sub = 0;
}

static int symbol_start(int c)
{
    return isalpha(c) || c == '_' || c == '.' || c == '$';
}

static int symbol_char(int c)
{
    return isalnum(c) || c == '_' || c == '.' || c == '$';
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c = tolower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : 99;
}

static void use_sym(struct value *v, struct sym *s)
{
    if (s->def_pass != pass)
        v->forward = 1;
    v->add = s;
    reduce(v);
}

static int parse_number(const char **p, struct value *v)
{
    const char *s = *p;
    uint64_t n = 0;
    int base = 10, digits = 0;

    /* Numeric local label reference: 1f, 2b. */
    {
        const char *q = s;
        while (isdigit((unsigned char)*q))
            q++;
        if ((*q == 'f' || *q == 'b') && !symbol_char((unsigned char)q[1])) {
            char *d = xstrndup(s, (size_t)(q - s));
            struct sym *l = sym_numeric(d, *q == 'f');
            free(d);
            *p = q + 1;
            if (!l) {
                error("undefined numeric label", s);
                return 0;
            }
            use_sym(v, l);
            return 1;
        }
    }
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        s += 2;
    } else if (s[0] == '0' && (s[1] == 'b' || s[1] == 'B')) {
        base = 2;
        s += 2;
    } else if (s[0] == '0') {
        base = 8;
        digits = 1;
        s++;
    }
    while (hexval((unsigned char)*s) < base) {
        n = n * (uint64_t)base + (uint64_t)hexval((unsigned char)*s);
        s++;
        digits++;
    }
    if (!digits || symbol_char((unsigned char)*s)) {
        error("bad number", *p);
        return 0;
    }
    *p = s;
    v->num = (int64_t)n;
    return 1;
}

static int parse_binary(const char **p, struct value *v, int level);

static int parse_primary(const char **p, struct value *v)
{
    skip_ws(p);
    v->num = 0;
    v->add = v->sub = 0;
    v->forward = 0;
    if (**p == '(') {
        (*p)++;
        if (!parse_binary(p, v, 0))
            return 0;
        skip_ws(p);
        if (**p != ')') {
            error("missing ')'", 0);
            return 0;
        }
        (*p)++;
        return 1;
    }
    if (**p == '-' || **p == '~' || **p == '+' || **p == '!') {
        char op = *(*p)++;
        if (!parse_primary(p, v))
            return 0;
        if (op == '+')
            return 1;
        if (op == '-') {
            struct sym *t = v->add;
            v->add = v->sub;
            v->sub = t;
            v->num = (int64_t)(0u - (uint64_t)v->num);
            return 1;
        }
        if (!is_const(v) && !v->forward) {
            error("operator needs a constant", 0);
            return 0;
        }
        v->num = op == '~' ? ~v->num : !v->num;
        v->add = v->sub = 0;
        return 1;
    }
    if (**p == '\'') {
        const char *s = *p + 1;
        int c = (unsigned char)*s;
        if (c == '\\' && s[1]) {
            c = (unsigned char)*++s;
            c = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == '0' ? 0 : c;
        }
        if (!*s) {
            error("bad character constant", 0);
            return 0;
        }
        s++;
        if (*s == '\'')
            s++;
        *p = s;
        v->num = c;
        return 1;
    }
    if (isdigit((unsigned char)**p))
        return parse_number(p, v);
    if (symbol_start((unsigned char)**p)) {
        const char *s = *p;
        char *name;
        while (symbol_char((unsigned char)*s))
            s++;
        name = xstrndup(*p, (size_t)(s - *p));
        *p = s;
        if (!strcmp(name, "."))
            use_sym(v, sym_dot());
        else
            use_sym(v, sym_get(name));
        free(name);
        return 1;
    }
    error("expected an expression", *p);
    return 0;
}

struct binop {
    const char *text;
    int level;
};

/* Longer operators come first so that "<<" is not read as "<". */
static const struct binop binops[] = {
    {"||", 0}, {"&&", 1}, {"==", 2}, {"!=", 2}, {"<>", 2}, {"<<", 5}, {">>", 5},
    {"<=", 2}, {">=", 2}, {"<", 2}, {">", 2}, {"+", 3}, {"-", 3},
    {"|", 4}, {"&", 4}, {"^", 4}, {"*", 5}, {"/", 5}, {"%", 5},
};

static int apply(struct value *a, const struct binop *op, struct value *b)
{
    const char *t = op->text;
    uint64_t x, y, r = 0;

    a->forward |= b->forward;
    if (!strcmp(t, "+") || !strcmp(t, "-")) {
        struct sym *badd = b->add, *bsub = b->sub;
        if (*t == '-') {
            badd = b->sub;
            bsub = b->add;
        }
        if ((a->add && badd) || (a->sub && bsub)) {
            if (a->forward)
                return 1;
            error("expression too complex", 0);
            return 0;
        }
        if (badd)
            a->add = badd;
        if (bsub)
            a->sub = bsub;
        a->num = (int64_t)(*t == '+' ? (uint64_t)a->num + (uint64_t)b->num
                                     : (uint64_t)a->num - (uint64_t)b->num);
        reduce(a);
        return 1;
    }
    if (!is_const(a) || !is_const(b)) {
        if (a->forward) {
            a->add = a->sub = 0;
            a->num = 0;
            return 1;
        }
        error("operator needs constant operands", t);
        return 0;
    }
    x = (uint64_t)a->num;
    y = (uint64_t)b->num;
    if (!strcmp(t, "*"))
        r = x * y;
    else if (!strcmp(t, "/") || !strcmp(t, "%")) {
        if (!y) {
            if (!a->forward) {
                error("division by zero", 0);
                return 0;
            }
        } else if (b->num == -1) {
            r = *t == '/' ? 0u - x : 0;
        } else {
            r = (uint64_t)(*t == '/' ? a->num / b->num : a->num % b->num);
        }
    } else if (!strcmp(t, "<<"))
        r = y < 64 ? x << y : 0;
    else if (!strcmp(t, ">>"))
        r = y < 64 ? x >> y : 0;
    else if (!strcmp(t, "|"))
        r = x | y;
    else if (!strcmp(t, "&"))
        r = x & y;
    else if (!strcmp(t, "^"))
        r = x ^ y;
    else if (!strcmp(t, "&&"))
        r = x && y;
    else if (!strcmp(t, "||"))
        r = x || y;
    else {
        int cond;
        if (!strcmp(t, "=="))
            cond = a->num == b->num;
        else if (!strcmp(t, "!=") || !strcmp(t, "<>"))
            cond = a->num != b->num;
        else if (!strcmp(t, "<="))
            cond = a->num <= b->num;
        else if (!strcmp(t, ">="))
            cond = a->num >= b->num;
        else if (!strcmp(t, "<"))
            cond = a->num < b->num;
        else
            cond = a->num > b->num;
        r = cond ? ~(uint64_t)0 : 0;
    }
    a->num = (int64_t)r;
    return 1;
}

static int parse_binary(const char **p, struct value *v, int level)
{
    if (level > 5)
        return parse_primary(p, v);
    if (!parse_binary(p, v, level + 1))
        return 0;
    for (;;) {
        const struct binop *op = 0;
        struct value rhs;
        int i;
        skip_ws(p);
        for (i = 0; i < (int)(sizeof binops / sizeof binops[0]); i++)
            if (!strncmp(*p, binops[i].text, strlen(binops[i].text))) {
                op = &binops[i];
                break;
            }
        if (!op || op->level != level)
            return 1;
        *p += strlen(op->text);
        if (!parse_binary(p, &rhs, level + 1) || !apply(v, op, &rhs))
            return 0;
    }
}

int parse_expr(const char **p, struct value *v)
{
    return parse_binary(p, v, 0);
}

int parse_whole_expr(const char *s, struct value *v)
{
    const char *p = s;
    if (!parse_expr(&p, v))
        return 0;
    skip_ws(&p);
    if (*p) {
        error("junk after expression", p);
        return 0;
    }
    return 1;
}
