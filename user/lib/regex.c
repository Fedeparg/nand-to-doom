#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "regex.h"
#include "util.h"

enum { I_CHAR, I_ANY, I_SET, I_BOL, I_EOL, I_WORDB, I_NWORDB, I_WSTART, I_WEND,
       I_SPLIT, I_JMP, I_SAVE, I_BACK, I_MARK, I_PROGRESS, I_MATCH };

struct inst {
    unsigned char op;
    int x, y;           /* targets (SPLIT, JMP), slot or group number, set index */
    unsigned char c;
};

struct set { unsigned char bits[32]; };

struct re {
    struct inst *code;
    int ncode, ccode;
    struct set *sets;
    int nsets;
    int flags, ngroups, nmarks, has_backref;
};

/* ---- parse tree ---- */

enum { T_EMPTY, T_CHAR, T_ANY, T_SET, T_ASSERT, T_CAT, T_ALT, T_REP, T_GROUP, T_BACK };

struct tree {
    int type;
    int a;              /* character, set index, assert opcode, group number */
    int min, max;       /* T_REP; max < 0 is unbounded */
    struct tree *l, *r;
};

struct parser {
    const char *p;
    struct re *re;
    const char *err;
    int depth;
    unsigned closed;    /* groups that are complete, for back-references */
};

static struct tree *node(int type, int a, struct tree *l, struct tree *r)
{
    struct tree *t = xmalloc(sizeof *t);
    t->type = type;
    t->a = a;
    t->min = t->max = 0;
    t->l = l;
    t->r = r;
    return t;
}

static void tree_free(struct tree *t)
{
    if (!t)
        return;
    tree_free(t->l);
    tree_free(t->r);
    free(t);
}

static void set_add(struct set *s, int c) { s->bits[(c & 255) >> 3] |= (unsigned char)(1 << (c & 7)); }
static int set_has(const struct set *s, int c) { return s->bits[(c & 255) >> 3] >> (c & 7) & 1; }

static int new_set(struct re *re, const struct set *s)
{
    re->sets = xrealloc(re->sets, (size_t)(re->nsets + 1) * sizeof *re->sets);
    re->sets[re->nsets] = *s;
    return re->nsets++;
}

static int class_test(const char *name, size_t n, int c)
{
    static const char *const names[] = { "alnum", "alpha", "blank", "cntrl", "digit", "graph",
                                         "lower", "print", "punct", "space", "upper", "xdigit" };
    int i;
    for (i = 0; i < 12; i++)
        if (strlen(names[i]) == n && !memcmp(names[i], name, n))
            break;
    switch (i) {
    case 0: return isalnum(c) != 0;
    case 1: return isalpha(c) != 0;
    case 2: return c == ' ' || c == '\t';
    case 3: return iscntrl(c) != 0;
    case 4: return isdigit(c) != 0;
    case 5: return isgraph(c) != 0;
    case 6: return islower(c) != 0;
    case 7: return isprint(c) != 0;
    case 8: return ispunct(c) != 0;
    case 9: return isspace(c) != 0;
    case 10: return isupper(c) != 0;
    case 11: return isxdigit(c) != 0;
    default: return -1;
    }
}

static void set_fold(struct re *re, struct set *s)
{
    int c;
    if (!(re->flags & RE_ICASE))
        return;
    for (c = 0; c < 256; c++)
        if (set_has(s, c)) {
            set_add(s, tolower(c));
            set_add(s, toupper(c));
        }
}

/* After the '[' of a bracket expression. */
static struct tree *bracket(struct parser *ps)
{
    struct set s;
    int negate = 0, first = 1, c, i;

    memset(&s, 0, sizeof s);
    if (*ps->p == '^') {
        negate = 1;
        ps->p++;
    }
    for (;; first = 0) {
        c = (unsigned char)*ps->p;
        if (!c) {
            ps->err = "unmatched [";
            break;
        }
        if (c == ']' && !first) {
            ps->p++;
            break;
        }
        if (c == '[' && (ps->p[1] == ':' || ps->p[1] == '.' || ps->p[1] == '=')) {
            char kind = ps->p[1];
            const char *q = ps->p + 2;
            while (*q && !(q[0] == kind && q[1] == ']'))
                q++;
            if (*q) {
                size_t n = (size_t)(q - (ps->p + 2));
                if (kind == ':') {
                    if (class_test(ps->p + 2, n, 'a') < 0) {
                        ps->err = "unknown character class";
                        break;
                    }
                    for (i = 0; i < 128; i++)
                        if (class_test(ps->p + 2, n, i))
                            set_add(&s, i);
                    ps->p = q + 2;
                    continue;
                }
                if (n == 1) {
                    c = (unsigned char)ps->p[2];
                    ps->p = q + 1;      /* the ']' is consumed below */
                }
            }
        }
        ps->p++;
        if (*ps->p == '-' && ps->p[1] && ps->p[1] != ']') {
            int hi = (unsigned char)ps->p[1];
            ps->p += 2;
            if (hi < c) {
                ps->err = "invalid range";
                break;
            }
            for (i = c; i <= hi; i++)
                set_add(&s, i);
        } else {
            set_add(&s, c);
        }
    }
    set_fold(ps->re, &s);
    if (negate)
        for (i = 0; i < 32; i++)
            s.bits[i] = (unsigned char)~s.bits[i];
    return node(T_SET, new_set(ps->re, &s), NULL, NULL);
}

static struct tree *literal(struct parser *ps, int c)
{
    if ((ps->re->flags & RE_ICASE) && isalpha(c)) {
        struct set s;
        memset(&s, 0, sizeof s);
        set_add(&s, c);
        set_fold(ps->re, &s);
        return node(T_SET, new_set(ps->re, &s), NULL, NULL);
    }
    return node(T_CHAR, c, NULL, NULL);
}

/* \w \W \s \S as extensions */
static struct tree *shorthand(struct parser *ps, int c)
{
    struct set s;
    int i, low = tolower(c);

    memset(&s, 0, sizeof s);
    for (i = 0; i < 256; i++) {
        int in = low == 'w' ? (i < 128 && (isalnum(i) || i == '_')) : (i < 128 && isspace(i));
        if (in != (c != low))
            set_add(&s, i);
    }
    return node(T_SET, new_set(ps->re, &s), NULL, NULL);
}

static struct tree *alternation(struct parser *ps);

static int ere(const struct parser *ps) { return ps->re->flags & RE_EXTENDED; }

static int at_alt_bar(const struct parser *ps)
{
    return ere(ps) ? *ps->p == '|' : ps->p[0] == '\\' && ps->p[1] == '|';
}

static int at_group_end(const struct parser *ps)
{
    return ere(ps) ? *ps->p == ')' && ps->depth > 0 : ps->p[0] == '\\' && ps->p[1] == ')';
}

static struct tree *group(struct parser *ps)
{
    int n = ++ps->re->ngroups;
    struct tree *t;

    ps->depth++;
    t = alternation(ps);
    if (!ps->err) {
        if (!at_group_end(ps))
            ps->err = "unmatched (";
        else
            ps->p += ere(ps) ? 1 : 2;
    }
    ps->depth--;
    if (n < RE_NSUB)
        ps->closed |= 1u << n;
    return node(T_GROUP, n, t, NULL);
}

/* One atom; `start` is true where ^ and a leading * are special in a BRE. */
static struct tree *atom(struct parser *ps, int start)
{
    int c = (unsigned char)*ps->p++;

    if (c == '.')
        return node(T_ANY, 0, NULL, NULL);
    if (c == '[')
        return bracket(ps);
    if (c == '^' && (ere(ps) || start))
        return node(T_ASSERT, I_BOL, NULL, NULL);
    if (c == '$') {
        if (ere(ps) || !*ps->p || (ps->p[0] == '\\' && (ps->p[1] == ')' || ps->p[1] == '|')))
            return node(T_ASSERT, I_EOL, NULL, NULL);
        return literal(ps, c);
    }
    if (ere(ps)) {
        if (c == '(')
            return group(ps);
        if (c == '*' || c == '+' || c == '?') {
            ps->err = "repetition operator with nothing to repeat";
            return node(T_EMPTY, 0, NULL, NULL);
        }
    }
    if (c != '\\')
        return literal(ps, c);
    c = (unsigned char)*ps->p;
    if (!c) {
        ps->err = "trailing backslash";
        return node(T_EMPTY, 0, NULL, NULL);
    }
    ps->p++;
    if (!ere(ps) && c == '(')
        return group(ps);
    if (c >= '1' && c <= '9') {
        if (!(ps->closed & 1u << (c - '0')))
            ps->err = "invalid back-reference";
        ps->re->has_backref = 1;
        return node(T_BACK, c - '0', NULL, NULL);
    }
    switch (c) {
    case 'w': case 'W': case 's': case 'S': return shorthand(ps, c);
    case 'b': return node(T_ASSERT, I_WORDB, NULL, NULL);
    case 'B': return node(T_ASSERT, I_NWORDB, NULL, NULL);
    case '<': return node(T_ASSERT, I_WSTART, NULL, NULL);
    case '>': return node(T_ASSERT, I_WEND, NULL, NULL);
    case 'n': return literal(ps, '\n');
    case 't': return literal(ps, '\t');
    default: return literal(ps, c);
    }
}

/* {m}, {m,}, {m,n}; p points after the brace. Returns 0 if it is not one: an error
 * after \{, plain characters after the { of an ERE. */
#define RE_DUP_LIMIT 255

static int interval(struct parser *ps, const char *p, int *min, int *max)
{
    int m = 0, n;

    if (!ere(ps))
        ps->err = "invalid interval";       /* until it proves to be one */
    if (!isdigit((unsigned char)*p) && *p != ',')
        return 0;
    for (; isdigit((unsigned char)*p); p++)
        if (m <= RE_DUP_LIMIT)
            m = m * 10 + *p - '0';
    n = m;
    if (*p == ',') {
        p++;
        n = -1;
        if (isdigit((unsigned char)*p))
            for (n = 0; isdigit((unsigned char)*p); p++)
                if (n <= RE_DUP_LIMIT)
                    n = n * 10 + *p - '0';
    }
    if (!ere(ps)) {
        if (*p++ != '\\')
            return 0;
    }
    if (*p++ != '}')
        return 0;
    ps->err = m > RE_DUP_LIMIT || n > RE_DUP_LIMIT || (n >= 0 && n < m) ? "invalid interval" : NULL;
    if (ps->err)
        return 0;
    *min = m;
    *max = n;
    ps->p = p;
    return 1;
}

static struct tree *sequence(struct parser *ps)
{
    struct tree *seq = NULL;
    int start = 1;

    while (*ps->p && !ps->err && !at_alt_bar(ps) && !at_group_end(ps)) {
        struct tree *t;
        if (!ere(ps) && start && *ps->p == '*') {
            ps->p++;
            t = literal(ps, '*');
        } else {
            t = atom(ps, start);
        }
        start = t->type == T_ASSERT && t->a == I_BOL && !ere(ps);
        while (!ps->err && !start) {
            int min, max;
            const char *p = ps->p;
            if (*p == '*') {
                min = 0;
                max = -1;
                ps->p++;
            } else if (ere(ps) ? *p == '+' : p[0] == '\\' && p[1] == '+') {
                min = 1;
                max = -1;
                ps->p += ere(ps) ? 1 : 2;
            } else if (ere(ps) ? *p == '?' : p[0] == '\\' && p[1] == '?') {
                min = 0;
                max = 1;
                ps->p += ere(ps) ? 1 : 2;
            } else if (ere(ps) ? *p == '{' && interval(ps, p + 1, &min, &max)
                               : p[0] == '\\' && p[1] == '{' && interval(ps, p + 2, &min, &max)) {
                /* consumed */
            } else {
                break;
            }
            t = node(T_REP, 0, t, NULL);
            t->min = min;
            t->max = max;
        }
        seq = seq ? node(T_CAT, 0, seq, t) : t;
    }
    return seq ? seq : node(T_EMPTY, 0, NULL, NULL);
}

static struct tree *alternation(struct parser *ps)
{
    struct tree *t = sequence(ps);
    while (!ps->err && at_alt_bar(ps)) {
        ps->p += ere(ps) ? 1 : 2;
        t = node(T_ALT, 0, t, sequence(ps));
    }
    return t;
}

/* ---- code generation ---- */

#define MAX_CODE 20000

static int emit(struct re *re, int op, int x, int y, int c)
{
    struct inst *i;
    if (re->ncode == re->ccode) {
        re->ccode = re->ccode ? re->ccode * 2 : 64;
        re->code = xrealloc(re->code, (size_t)re->ccode * sizeof *re->code);
    }
    i = &re->code[re->ncode];
    i->op = (unsigned char)op;
    i->x = x;
    i->y = y;
    i->c = (unsigned char)c;
    return re->ncode++;
}

static void gen(struct re *re, const struct tree *t)
{
    int split, jmp, loop, i, mark;

    if (re->ncode > MAX_CODE)
        return;
    switch (t->type) {
    case T_CHAR: emit(re, I_CHAR, 0, 0, t->a); break;
    case T_ANY: emit(re, I_ANY, 0, 0, 0); break;
    case T_SET: emit(re, I_SET, t->a, 0, 0); break;
    case T_ASSERT: emit(re, t->a, 0, 0, 0); break;
    case T_BACK: emit(re, I_BACK, t->a, 0, 0); break;
    case T_CAT:
        gen(re, t->l);
        gen(re, t->r);
        break;
    case T_ALT:
        split = emit(re, I_SPLIT, 0, 0, 0);
        re->code[split].x = re->ncode;
        gen(re, t->l);
        jmp = emit(re, I_JMP, 0, 0, 0);
        re->code[split].y = re->ncode;
        gen(re, t->r);
        re->code[jmp].x = re->ncode;
        break;
    case T_GROUP:
        if (t->a < RE_NSUB)
            emit(re, I_SAVE, 2 * t->a, 0, 0);
        gen(re, t->l);
        if (t->a < RE_NSUB)
            emit(re, I_SAVE, 2 * t->a + 1, 0, 0);
        break;
    case T_REP:
        for (i = 0; i < t->min; i++)
            gen(re, t->l);
        if (t->max < 0) {
            mark = re->nmarks++;
            loop = emit(re, I_SPLIT, 0, 0, 0);
            re->code[loop].x = re->ncode;
            emit(re, I_MARK, mark, 0, 0);
            gen(re, t->l);
            emit(re, I_PROGRESS, mark, 0, 0);
            emit(re, I_JMP, loop, 0, 0);
            re->code[loop].y = re->ncode;
        } else {
            int n = t->max - t->min;
            int *at = xmalloc((size_t)(n + 1) * sizeof *at);
            for (i = 0; i < n; i++) {
                at[i] = emit(re, I_SPLIT, 0, 0, 0);
                re->code[at[i]].x = re->ncode;
                gen(re, t->l);
            }
            for (i = 0; i < n; i++)
                re->code[at[i]].y = re->ncode;
            free(at);
        }
        break;
    default:
        break;
    }
}

struct re *re_compile(const char *pattern, int flags, const char **err)
{
    struct re *re = xmalloc(sizeof *re);
    struct parser ps;
    struct tree *t;

    memset(re, 0, sizeof *re);
    re->flags = flags;
    ps.p = pattern;
    ps.re = re;
    ps.err = NULL;
    ps.depth = 0;
    ps.closed = 0;
    t = alternation(&ps);
    if (!ps.err && *ps.p)
        ps.err = "unmatched )";
    if (!ps.err) {
        emit(re, I_SAVE, 0, 0, 0);
        gen(re, t);
        emit(re, I_SAVE, 1, 0, 0);
        emit(re, I_MATCH, 0, 0, 0);
        if (re->ncode > MAX_CODE)
            ps.err = "regular expression too big";
    }
    tree_free(t);
    if (ps.err) {
        if (err)
            *err = ps.err;
        re_free(re);
        return NULL;
    }
    return re;
}

void re_free(struct re *re)
{
    if (!re)
        return;
    free(re->code);
    free(re->sets);
    free(re);
}

int re_groups(const struct re *re) { return re->ngroups; }

/* ---- matching ---- */

static int is_word(int c) { return c < 128 && (isalnum(c) || c == '_'); }

struct text {
    const char *s;
    size_t len;
    int notbol;
};

static int assert_ok(int op, const struct text *t, size_t pos)
{
    int before = pos > 0 && is_word((unsigned char)t->s[pos - 1]);
    int after = pos < t->len && is_word((unsigned char)t->s[pos]);

    switch (op) {
    case I_BOL: return pos == 0 && !t->notbol;
    case I_EOL: return pos == t->len;
    case I_WORDB: return before != after;
    case I_NWORDB: return before == after;
    case I_WSTART: return !before && after;
    default: return before && !after;           /* I_WEND */
    }
}

static int consumes(const struct re *re, const struct inst *i, int c)
{
    switch (i->op) {
    case I_CHAR: return c == i->c;
    case I_ANY: return 1;
    case I_SET: return set_has(&re->sets[i->x], c);
    default: return 0;
    }
}

/* ---- backtracker ---- */

struct frame {
    int pc;             /* -1: restore slot `slot` to `pos` */
    int slot;
    size_t pos;
};

struct stack {
    struct frame *f;
    size_t n, cap;
};

static void push(struct stack *s, int pc, int slot, size_t pos)
{
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 64;
        s->f = xrealloc(s->f, s->cap * sizeof *s->f);
    }
    s->f[s->n].pc = pc;
    s->f[s->n].slot = slot;
    s->f[s->n].pos = pos;
    s->n++;
}

/* Matches anchored at `start`. want == RE_NONE: find the longest end (all paths
 * are explored); otherwise stop at the first path, in priority order, that ends
 * exactly at `want`. m receives the offsets of the chosen path. */
static int backtrack(const struct re *re, const struct text *t, size_t start, size_t want, size_t *m)
{
    int nslots = 2 * RE_NSUB + re->nmarks, found = 0, i;
    size_t *slot = xmalloc((size_t)nslots * sizeof *slot), best = 0;
    struct stack st = { NULL, 0, 0 };
    unsigned char *seen = NULL;
    size_t span = t->len - start + 1, steps = 0;

    if (!re->has_backref && span <= (1u << 24) / (size_t)re->ncode) {
        size_t bytes = (span * (size_t)re->ncode + 7) / 8;
        seen = xmalloc(bytes);
        memset(seen, 0, bytes);
    }
    for (i = 0; i < nslots; i++)
        slot[i] = RE_NONE;
    push(&st, 0, 0, start);
    while (st.n) {
        struct frame f = st.f[--st.n];
        int pc = f.pc;
        size_t pos = f.pos;

        if (pc < 0) {
            slot[f.slot] = pos;
            continue;
        }
        for (;;) {
            const struct inst *in = &re->code[pc];
            if (seen) {
                size_t bit = (pos - start) * (size_t)re->ncode + (size_t)pc;
                if (seen[bit / 8] & (1 << (bit % 8)))
                    break;
                seen[bit / 8] |= (unsigned char)(1 << (bit % 8));
            } else if (++steps > 20000000) {
                st.n = 0;               /* give up on a pathological pattern */
                break;
            }
            if (in->op == I_CHAR || in->op == I_ANY || in->op == I_SET) {
                if (pos >= t->len || !consumes(re, in, (unsigned char)t->s[pos]))
                    break;
                pos++;
                pc++;
            } else if (in->op == I_SPLIT) {
                push(&st, in->y, 0, pos);
                pc = in->x;
            } else if (in->op == I_JMP) {
                pc = in->x;
            } else if (in->op == I_SAVE) {
                push(&st, -1, in->x, slot[in->x]);
                slot[in->x] = pos;
                pc++;
            } else if (in->op == I_MARK) {
                int k = 2 * RE_NSUB + in->x;
                push(&st, -1, k, slot[k]);
                slot[k] = pos;
                pc++;
            } else if (in->op == I_PROGRESS) {
                if (!seen && slot[2 * RE_NSUB + in->x] == pos)
                    break;
                pc++;
            } else if (in->op == I_BACK) {
                size_t a = slot[2 * in->x], b = slot[2 * in->x + 1], k;
                if (a == RE_NONE || b == RE_NONE || b - a > t->len - pos)
                    break;
                for (k = 0; k < b - a; k++) {
                    int x = (unsigned char)t->s[a + k], y = (unsigned char)t->s[pos + k];
                    if (x != y && (!(re->flags & RE_ICASE) || tolower(x) != tolower(y)))
                        break;
                }
                if (k < b - a)
                    break;
                pos += b - a;
                pc++;
            } else if (in->op == I_MATCH) {
                if (want == RE_NONE ? (!found || pos > best) : pos == want) {
                    found = 1;
                    best = pos;
                    memcpy(m, slot, 2 * RE_NSUB * sizeof *m);
                    if (want != RE_NONE || pos == t->len)
                        st.n = 0;
                }
                break;
            } else {
                if (!assert_ok(in->op, t, pos))
                    break;
                pc++;
            }
        }
    }
    free(seen);
    free(st.f);
    free(slot);
    return found;
}

/* ---- automaton simulation ---- */

struct thread { int pc; size_t start; };

struct list {
    struct thread *t;
    int n;
};

struct sim {
    const struct re *re;
    const struct text *t;
    unsigned long *mark;        /* step at which each pc was last added */
    unsigned long step;
    int *work;
};

/* Add pc and everything reachable without consuming input. Threads are added in
 * order of increasing start, so the first one to claim a state is leftmost. */
static void add(struct sim *s, struct list *l, int pc, size_t start, size_t pos)
{
    int n = 0;

    s->work[n++] = pc;
    while (n) {
        const struct inst *in;
        pc = s->work[--n];
        if (s->mark[pc] == s->step)
            continue;
        s->mark[pc] = s->step;
        in = &s->re->code[pc];
        switch (in->op) {
        case I_JMP:
            s->work[n++] = in->x;
            break;
        case I_SPLIT:
            s->work[n++] = in->y;
            s->work[n++] = in->x;
            break;
        case I_SAVE: case I_MARK: case I_PROGRESS:
            s->work[n++] = pc + 1;
            break;
        case I_BOL: case I_EOL: case I_WORDB: case I_NWORDB: case I_WSTART: case I_WEND:
            if (assert_ok(in->op, s->t, pos))
                s->work[n++] = pc + 1;
            break;
        default:
            l->t[l->n].pc = pc;
            l->t[l->n].start = start;
            l->n++;
            break;
        }
    }
}

static int simulate(const struct re *re, const struct text *t, size_t from, size_t *so, size_t *eo)
{
    struct list cur, next, tmp;
    struct sim s;
    size_t pos;
    int i, found = 0;

    s.re = re;
    s.t = t;
    s.mark = xmalloc((size_t)re->ncode * sizeof *s.mark);
    memset(s.mark, 0, (size_t)re->ncode * sizeof *s.mark);
    s.work = xmalloc((size_t)(2 * re->ncode + 2) * sizeof *s.work);
    cur.t = xmalloc((size_t)re->ncode * sizeof *cur.t);
    next.t = xmalloc((size_t)re->ncode * sizeof *next.t);
    cur.n = 0;
    s.step = 1;
    for (pos = from;; pos++) {
        if (!found)
            add(&s, &cur, 0, pos, pos);
        s.step++;
        next.n = 0;
        for (i = 0; i < cur.n; i++) {
            const struct inst *in = &re->code[cur.t[i].pc];
            if (found && cur.t[i].start > *so)
                continue;
            if (in->op == I_MATCH) {
                if (!found || cur.t[i].start < *so || (cur.t[i].start == *so && pos > *eo)) {
                    found = 1;
                    *so = cur.t[i].start;
                    *eo = pos;
                }
            } else if (pos < t->len && consumes(re, in, (unsigned char)t->s[pos])) {
                add(&s, &next, cur.t[i].pc + 1, cur.t[i].start, pos + 1);
            }
        }
        tmp = cur;
        cur = next;
        next = tmp;
        if (pos >= t->len || (found && !cur.n))
            break;
    }
    free(cur.t);
    free(next.t);
    free(s.work);
    free(s.mark);
    return found;
}

int re_search(const struct re *re, const char *str, size_t len, size_t from, int notbol, size_t *m)
{
    struct text t;
    size_t local[2 * RE_NSUB], so = 0, eo = 0;
    int i;

    t.s = str;
    t.len = len;
    t.notbol = notbol;
    if (from > len)
        return 0;
    if (!m)
        m = local;
    if (re->has_backref) {
        for (; from <= len; from++)
            if (backtrack(re, &t, from, RE_NONE, m))
                return 1;
        return 0;
    }
    if (!simulate(re, &t, from, &so, &eo))
        return 0;
    for (i = 0; i < 2 * RE_NSUB; i++)
        m[i] = RE_NONE;
    m[0] = so;
    m[1] = eo;
    if (re->ngroups && m != local)
        backtrack(re, &t, so, eo, m);
    return 1;
}
