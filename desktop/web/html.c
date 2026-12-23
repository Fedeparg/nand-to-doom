/* The tokenizer and the tree building follow the HTML standard in what well-formed and slightly
 * broken pages need: optional end tags, unknown elements, stray end tags, raw text. */
#include "html.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "../lib/gfx.h"

#define MAX_DEPTH 200
#define MAX_PARTS 100000                /* elements, attributes and texts; the rest of the page is left out */

static const char *const tag_names[] = {
    "",
#define HTML_NAME(name) #name,
    HTML_TAGS(HTML_NAME)
};
#define NTAGS ((int)(sizeof tag_names / sizeof *tag_names))

struct parser {
    struct document *d;
    const char *s, *end;
    struct node *at;                    /* new nodes go in here */
    int depth;
    int parts;
};

/* ---- entities ---- */

static const struct { const char *name; unsigned short code; } entities[] = {
    { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' }, { "nbsp", 0xa0 }, { "iexcl", 0xa1 }, { "cent", 0xa2 },
    { "pound", 0xa3 }, { "curren", 0xa4 }, { "yen", 0xa5 }, { "brvbar", 0xa6 }, { "sect", 0xa7 }, { "uml", 0xa8 }, { "copy", 0xa9 },
    { "ordf", 0xaa }, { "laquo", 0xab }, { "not", 0xac }, { "shy", 0xad }, { "reg", 0xae }, { "macr", 0xaf }, { "deg", 0xb0 },
    { "plusmn", 0xb1 }, { "sup2", 0xb2 }, { "sup3", 0xb3 }, { "acute", 0xb4 }, { "micro", 0xb5 }, { "para", 0xb6 }, { "middot", 0xb7 },
    { "cedil", 0xb8 }, { "sup1", 0xb9 }, { "ordm", 0xba }, { "raquo", 0xbb }, { "frac14", 0xbc }, { "frac12", 0xbd }, { "frac34", 0xbe },
    { "iquest", 0xbf }, { "Agrave", 0xc0 }, { "Aacute", 0xc1 }, { "Acirc", 0xc2 }, { "Atilde", 0xc3 }, { "Auml", 0xc4 }, { "Aring", 0xc5 },
    { "AElig", 0xc6 }, { "Ccedil", 0xc7 }, { "Egrave", 0xc8 }, { "Eacute", 0xc9 }, { "Ecirc", 0xca }, { "Euml", 0xcb }, { "Igrave", 0xcc },
    { "Iacute", 0xcd }, { "Icirc", 0xce }, { "Iuml", 0xcf }, { "ETH", 0xd0 }, { "Ntilde", 0xd1 }, { "Ograve", 0xd2 }, { "Oacute", 0xd3 },
    { "Ocirc", 0xd4 }, { "Otilde", 0xd5 }, { "Ouml", 0xd6 }, { "times", 0xd7 }, { "Oslash", 0xd8 }, { "Ugrave", 0xd9 }, { "Uacute", 0xda },
    { "Ucirc", 0xdb }, { "Uuml", 0xdc }, { "Yacute", 0xdd }, { "THORN", 0xde }, { "szlig", 0xdf }, { "agrave", 0xe0 }, { "aacute", 0xe1 },
    { "acirc", 0xe2 }, { "atilde", 0xe3 }, { "auml", 0xe4 }, { "aring", 0xe5 }, { "aelig", 0xe6 }, { "ccedil", 0xe7 }, { "egrave", 0xe8 },
    { "eacute", 0xe9 }, { "ecirc", 0xea }, { "euml", 0xeb }, { "igrave", 0xec }, { "iacute", 0xed }, { "icirc", 0xee }, { "iuml", 0xef },
    { "eth", 0xf0 }, { "ntilde", 0xf1 }, { "ograve", 0xf2 }, { "oacute", 0xf3 }, { "ocirc", 0xf4 }, { "otilde", 0xf5 }, { "ouml", 0xf6 },
    { "divide", 0xf7 }, { "oslash", 0xf8 }, { "ugrave", 0xf9 }, { "uacute", 0xfa }, { "ucirc", 0xfb }, { "uuml", 0xfc }, { "yacute", 0xfd },
    { "thorn", 0xfe }, { "yuml", 0xff }, { "OElig", 0x152 }, { "oelig", 0x153 }, { "Scaron", 0x160 }, { "scaron", 0x161 }, { "euro", 0x20ac },
    { "ndash", 0x2013 }, { "mdash", 0x2014 }, { "lsquo", 0x2018 }, { "rsquo", 0x2019 }, { "sbquo", 0x201a }, { "ldquo", 0x201c },
    { "rdquo", 0x201d }, { "bdquo", 0x201e }, { "bull", 0x2022 }, { "hellip", 0x2026 }, { "trade", 0x2122 }, { "larr", 0x2190 },
    { "uarr", 0x2191 }, { "rarr", 0x2192 }, { "darr", 0x2193 }, { "minus", 0x2212 }, { "le", 0x2264 }, { "ge", 0x2265 }, { "ne", 0x2260 },
    { "ensp", 0x2002 }, { "emsp", 0x2003 }, { "thinsp", 0x2009 }
};

/* Reads the reference at s ("&..."); returns its length, or 0 if it is only an ampersand. */
static int entity(const char *s, const char *end, int in_attr, unsigned *code)
{
    static const unsigned short cp1252[32] = {
        0x20ac, 0x81, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160, 0x2039, 0x152, 0x8d, 0x17d, 0x8f, 0x90, 0x2018, 0x2019,
        0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178
    };
    const char *p = s + 1;
    unsigned v = 0, i;
    int n;

    if (p < end && *p == '#') {
        int hex = ++p < end && (*p | 32) == 'x';
        const char *digits = p += hex;
        while (p < end && (hex ? isxdigit((unsigned char)*p) : isdigit((unsigned char)*p))) {
            if (v < 0x110000) v = v * (hex ? 16 : 10) + (unsigned)(isdigit((unsigned char)*p) ? *p - '0' : (*p | 32) - 'a' + 10);
            p++;
        }
        if (p == digits) return 0;
        if (p < end && *p == ';') p++;
        *code = v >= 0x80 && v < 0xa0 ? cp1252[v - 0x80] : !v || v >= 0x110000 || (v >= 0xd800 && v < 0xe000) ? 0xfffd : v;
        return (int)(p - s);
    }
    while (p < end && isalnum((unsigned char)*p) && p - s < 10) p++;
    n = (int)(p - s) - 1;
    if (p >= end || *p != ';') {
        if (in_attr) return 0;          /* "?a=1&copy=2" is not a copyright sign */
    }
    for (i = 0; i < sizeof entities / sizeof *entities; i++)
        if (!strncmp(entities[i].name, s + 1, (size_t)n) && !entities[i].name[n]) {
            if ((p >= end || *p != ';') && entities[i].code > 0xff) return 0;
            *code = entities[i].code;
            return n + 1 + (p < end && *p == ';');
        }
    return 0;
}

static const char *decode(struct arena *a, const char *s, int len, int in_attr, int *out_len)
{
    char *d = arena_get(a, (size_t)len + 4), *q = d;      /* a reference is never shorter than its UTF-8 */
    const char *end = s + len;
    while (s < end) {
        unsigned c;
        int n = *s == '&' ? entity(s, end, in_attr, &c) : 0;
        if (n) {
            q += utf8_put(q, c);
            s += n;
        } else if (*s == '\r') {
            if (s + 1 == end || s[1] != '\n') *q++ = '\n';
            s++;
        } else {
            *q++ = *s++;
        }
    }
    if (out_len) *out_len = (int)(q - d);
    return d;
}

/* ---- the tree ---- */

const char *node_attr(const struct node *n, const char *name)
{
    const struct attr *a;
    for (a = n->attrs; a; a = a->next)
        if (!strcmp(a->name, name)) return a->value;
    return NULL;
}

struct node *node_after(const struct node *n, const struct node *root)
{
    if (n->first) return n->first;
    while (n != root && !n->next) n = n->parent;
    return n == root ? NULL : n->next;
}

struct node *node_find(struct node *root, int tag)
{
    struct node *n;
    for (n = root; n; n = node_after(n, root))
        if (n->tag == tag) return n;
    return NULL;
}

void node_text(const struct node *n, struct text *out)
{
    const struct node *c;
    if (n->tag == TAG_NONE) text_add(out, n->text, n->len);
    for (c = n->first; c; c = c->next) node_text(c, out);
}

static struct node *add(struct parser *p, struct node *parent, int tag, const char *name)
{
    struct node *n = arena_get(&p->d->mem, sizeof *n);
    n->tag = tag;
    n->name = name;
    n->parent = parent;
    if (parent->last) parent->last->next = n;
    else parent->first = n;
    parent->last = n;
    p->parts++;
    return n;
}

static int is(int tag, const unsigned char *list)
{
    for (; *list; list++)
        if (*list == tag) return 1;
    return 0;
}

static const unsigned char voids[] = { TAG_base, TAG_br, TAG_col, TAG_hr, TAG_img, TAG_input, TAG_link, TAG_meta, 0 };
static const unsigned char heads[] = { TAG_base, TAG_link, TAG_meta, TAG_script, TAG_style, TAG_title, TAG_template, 0 };
static const unsigned char raws[] = { TAG_script, TAG_style, TAG_textarea, TAG_title, TAG_iframe, 0 };
static const unsigned char blocks[] = {     /* they end an open p */
    TAG_address, TAG_article, TAG_aside, TAG_blockquote, TAG_center, TAG_details, TAG_dir, TAG_div, TAG_dl, TAG_dd, TAG_dt, TAG_fieldset,
    TAG_figcaption, TAG_figure, TAG_footer, TAG_form, TAG_h1, TAG_h2, TAG_h3, TAG_h4, TAG_h5, TAG_h6, TAG_header, TAG_hr, TAG_li,
    TAG_main, TAG_menu, TAG_nav, TAG_ol, TAG_p, TAG_pre, TAG_section, TAG_summary, TAG_table, TAG_ul, 0
};
/* An end tag, or an implied end, does not reach out of these. */
static const unsigned char walls[] = { TAG_table, TAG_td, TAG_th, TAG_caption, TAG_button, TAG_body, TAG_html, 0 };
static const unsigned char lists[] = { TAG_ul, TAG_ol, TAG_menu, TAG_dir, TAG_dl, 0 };

static void leave(struct parser *p, struct node *n)     /* n and what is open inside */
{
    const struct node *k;
    p->at = n->parent;
    for (p->depth = 0, k = p->at; k; k = k->parent) p->depth++;
}

/* The innermost open element of that kind; not beyond an element of the list stop. */
static struct node *open_one(struct parser *p, int tag, const char *name, const unsigned char *stop)
{
    struct node *n;
    for (n = p->at; n && n != p->d->html; n = n->parent) {
        if (n->tag == tag && (tag != TAG_OTHER || !strcmp(n->name, name))) return n;
        if (stop && is(n->tag, stop)) return NULL;
    }
    return NULL;
}

static void close_one(struct parser *p, int tag, const unsigned char *stop)
{
    struct node *n = open_one(p, tag, NULL, stop);
    if (n) leave(p, n);
}

static void need_body(struct parser *p)
{
    if (p->d->body) return;
    p->d->body = add(p, p->d->html, TAG_body, "body");
    p->at = p->d->body;
}

static void add_text(struct parser *p, const char *s, int len, int raw)
{
    struct node *n;
    int i;
    if (!raw) {
        for (i = 0; i < len && isspace((unsigned char)s[i]); i++) {}
        if (i == len && (!p->d->body || p->at->tag == TAG_table || p->at->tag == TAG_tr || p->at->tag == TAG_tbody)) return;
        need_body(p);
    }
    n = add(p, p->at, TAG_NONE, "");
    if (raw == 2) n->text = arena_text(&p->d->mem, s, len), n->len = len;
    else n->text = decode(&p->d->mem, s, len, 0, &n->len);
}

/* What the start of this element ends or needs around it */
static void prepare(struct parser *p, int tag)
{
    if (is(tag, blocks)) close_one(p, TAG_p, walls);
    switch (tag) {
    case TAG_li: close_one(p, TAG_li, lists); break;
    case TAG_dd: case TAG_dt:
        close_one(p, TAG_dd, lists);
        close_one(p, TAG_dt, lists);
        break;
    case TAG_option: close_one(p, TAG_option, NULL); break;
    case TAG_h1: case TAG_h2: case TAG_h3: case TAG_h4: case TAG_h5: case TAG_h6:
        if (p->at->tag >= TAG_h1 && p->at->tag <= TAG_h6) leave(p, p->at);
        break;
    case TAG_a: close_one(p, TAG_a, walls); break;
    case TAG_tbody: case TAG_thead: case TAG_tfoot: case TAG_tr: case TAG_td: case TAG_th: case TAG_caption: {
        struct node *table = open_one(p, TAG_table, NULL, NULL), *n;
        if (!table) break;
        for (n = p->at; n != table; n = n->parent) {    /* up to the right level */
            if ((tag == TAG_td || tag == TAG_th) && n->tag == TAG_tr) break;
            if (tag == TAG_tr && (n->tag == TAG_tbody || n->tag == TAG_thead || n->tag == TAG_tfoot)) break;
        }
        if (p->at != n) {
            struct node *c = p->at;
            while (c->parent != n) c = c->parent;
            leave(p, c);
        }
        if ((tag == TAG_td || tag == TAG_th) && p->at->tag != TAG_tr) {
            p->at = add(p, p->at, TAG_tr, "tr");
            p->depth++;
        }
        break;
    }
    default: break;
    }
}

static int name_char(int c) { return !isspace(c) && c != '>' && c != '/' && c != '='; }

/* p->s is after "<name". Returns the attributes and leaves p->s after ">". */
static struct attr *attributes(struct parser *p, int *self_closing)
{
    struct attr *first = NULL, **last = &first;
    *self_closing = 0;
    for (;;) {
        const char *name, *value = "";
        int n, len = 0, i;
        char *lower;
        struct attr *a;
        while (p->s < p->end && (isspace((unsigned char)*p->s) || *p->s == '/')) *self_closing = *p->s++ == '/';
        if (p->s >= p->end) return first;
        if (*p->s == '>') {
            p->s++;
            return first;
        }
        *self_closing = 0;
        name = p->s;
        if (*p->s == '=') p->s++;       /* odd, but a name */
        while (p->s < p->end && name_char((unsigned char)*p->s)) p->s++;
        n = (int)(p->s - name);
        while (p->s < p->end && isspace((unsigned char)*p->s)) p->s++;
        if (p->s < p->end && *p->s == '=') {
            p->s++;
            while (p->s < p->end && isspace((unsigned char)*p->s)) p->s++;
            if (p->s < p->end && (*p->s == '"' || *p->s == '\'')) {
                char q = *p->s++;
                value = p->s;
                while (p->s < p->end && *p->s != q) p->s++;
                len = (int)(p->s - value);
                if (p->s < p->end) p->s++;
            } else {
                value = p->s;
                while (p->s < p->end && !isspace((unsigned char)*p->s) && *p->s != '>') p->s++;
                len = (int)(p->s - value);
            }
        }
        if (p->parts >= MAX_PARTS) continue;
        p->parts++;
        lower = arena_text(&p->d->mem, name, n);
        for (i = 0; i < n; i++) lower[i] = (char)tolower((unsigned char)lower[i]);
        a = arena_get(&p->d->mem, sizeof *a);
        a->name = lower;
        a->value = decode(&p->d->mem, value, len, 1, NULL);
        *last = a;
        last = &a->next;
    }
}

static int find_tag(const char *name)
{
    int lo = 1, hi = NTAGS - 1;
    while (lo <= hi) {                  /* the list is sorted */
        int mid = (lo + hi) / 2, c = strcmp(name, tag_names[mid]);
        if (!c) return mid;
        if (c < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return TAG_OTHER;
}

static const char *read_name(struct parser *p, int *tag)
{
    const char *s = p->s;
    char *name;
    int n, i;
    while (p->s < p->end && !isspace((unsigned char)*p->s) && *p->s != '>' && *p->s != '/') p->s++;
    n = (int)(p->s - s);
    name = arena_text(&p->d->mem, s, n);
    for (i = 0; i < n; i++) name[i] = (char)tolower((unsigned char)name[i]);
    *tag = find_tag(name);
    return *tag == TAG_OTHER ? name : tag_names[*tag];
}

/* Everything up to </name is text. */
static void raw_text(struct parser *p, struct node *n)
{
    const char *s = p->s;
    int len = (int)strlen(n->name), skip = n->tag == TAG_textarea && s < p->end && *s == '\n', i;
    for (; p->s < p->end; p->s++) {
        if (*p->s != '<' || p->end - p->s < len + 2 || p->s[1] != '/') continue;
        for (i = 0; i < len && tolower((unsigned char)p->s[2 + i]) == n->name[i]; i++) {}
        if (i == len) break;
    }
    if (p->s > s + skip) {
        struct node *was = p->at;
        p->at = n;
        add_text(p, s + skip, (int)(p->s - s) - skip, n->tag == TAG_script || n->tag == TAG_style ? 2 : 1);
        p->at = was;
    }
    while (p->s < p->end && *p->s++ != '>') {}
}

static void merge(struct node *n, struct attr *a)       /* a second <html> or <body> adds what is new */
{
    while (a) {
        struct attr *next = a->next;
        if (!node_attr(n, a->name)) a->next = n->attrs, n->attrs = a;
        a = next;
    }
}

static void start_tag(struct parser *p)
{
    int tag, closed;
    const char *name = read_name(p, &tag);
    struct attr *attrs = attributes(p, &closed);
    struct node *n;

    if (tag == TAG_html || tag == TAG_head) {
        merge(tag == TAG_html ? p->d->html : p->d->head, attrs);
        return;
    }
    if (tag == TAG_body) {
        need_body(p);
        merge(p->d->body, attrs);
        return;
    }
    if (!p->d->body && is(tag, heads)) {
        n = add(p, p->d->head, tag, name);
        n->attrs = attrs;
        if (is(tag, raws)) raw_text(p, n);
        return;
    }
    need_body(p);
    prepare(p, tag);
    n = add(p, p->at, tag, name);
    n->attrs = attrs;
    if (is(tag, raws)) {
        raw_text(p, n);
        return;
    }
    if (is(tag, voids) || (closed && tag == TAG_OTHER) || p->depth >= MAX_DEPTH) return;
    p->at = n;
    p->depth++;
    if (tag == TAG_pre && p->s < p->end && *p->s == '\n') p->s++;
}

static void end_tag(struct parser *p)
{
    int tag, closed;
    const char *name = read_name(p, &tag);
    struct node *n;

    attributes(p, &closed);
    if (tag == TAG_br) {
        need_body(p);
        add(p, p->at, TAG_br, "br");
        return;
    }
    if (!p->d->body || tag == TAG_body || tag == TAG_html || tag == TAG_head) return;  /* what follows still belongs to the body */
    n = open_one(p, tag, name, is(tag, walls) || tag == TAG_tr || tag == TAG_tbody || tag == TAG_thead || tag == TAG_tfoot ? NULL : walls);
    if (n) leave(p, n);
}

static void parse(struct parser *p)
{
    static const char note[] = "[The page is too big: its rest is missing.]";
    while (p->s < p->end) {
        if (p->parts >= MAX_PARTS) {
            need_body(p);
            p->at = add(p, p->d->body, TAG_p, "p");
            add_text(p, note, (int)sizeof note - 1, 0);
            return;
        }
        const char *s = p->s, *q;
        if (*s != '<') {
            q = memchr(s, '<', (size_t)(p->end - s));
            p->s = q ? q : p->end;
            add_text(p, s, (int)(p->s - s), 0);
            continue;
        }
        if (p->end - s >= 4 && !memcmp(s, "<!--", 4)) {
            for (q = s + 4; q < p->end && !(*q == '>' && q[-1] == '-' && q[-2] == '-'); q++) {}
            p->s = q < p->end ? q + 1 : p->end;
        } else if (p->end - s >= 2 && (s[1] == '!' || s[1] == '?')) {
            q = memchr(s, '>', (size_t)(p->end - s));
            p->s = q ? q + 1 : p->end;
        } else if (p->end - s >= 3 && s[1] == '/' && isalpha((unsigned char)s[2])) {
            p->s += 2;
            end_tag(p);
        } else if (p->end - s >= 2 && isalpha((unsigned char)s[1])) {
            p->s++;
            start_tag(p);
        } else {                        /* only a character */
            q = memchr(s + 1, '<', (size_t)(p->end - s - 1));
            p->s = q ? q : p->end;
            add_text(p, s, (int)(p->s - s), 0);
        }
    }
}

/* Is it UTF-8 as a whole? */
static int looks_utf8(const char *s, int len)
{
    int i, used;
    for (i = 0; i < len; i += used)
        if (utf8_next(s + i, len - i, &used) == 0xfffd && used == 1) return i >= len - 3;
    return 1;
}

static int names_latin(const char *s)
{
    char b[24];
    int i;
    for (i = 0; s[i] && i < 23; i++) b[i] = (char)tolower((unsigned char)s[i]);
    b[i] = 0;
    return !strncmp(b, "iso-8859-1", 10) || !strncmp(b, "latin", 5) || !strncmp(b, "windows-1252", 12);
}

struct document *html_parse(const char *s, int len, const char *charset)
{
    struct document *d = calloc(1, sizeof *d);
    struct parser p;
    struct node root;

    if (!d) return NULL;
    if (len >= 3 && !memcmp(s, "\357\273\277", 3)) s += 3, len -= 3;
    else if (names_latin(charset) || !looks_utf8(s, len)) {     /* one byte per character */
        char *t = arena_get(&d->mem, 2 * (size_t)len + 1), *q = t;
        int i;
        for (i = 0; i < len; i++) q += utf8_put(q, (unsigned char)s[i]);
        s = t;
        len = (int)(q - t);
    }
    memset(&p, 0, sizeof p);
    memset(&root, 0, sizeof root);
    p.d = d;
    p.s = s;
    p.end = s + len;
    d->html = add(&p, &root, TAG_html, "html");
    d->html->parent = NULL;
    d->head = add(&p, d->html, TAG_head, "head");
    p.at = d->head;
    parse(&p);
    need_body(&p);
    return d;
}

void html_free(struct document *d)
{
    if (!d) return;
    arena_free(&d->mem);
    free(d);
}

void html_dump(const struct node *n, int depth, struct text *out)
{
    const struct attr *a;
    const struct node *c;
    text_printf(out, "%*s", depth * 2, "");
    if (n->tag == TAG_NONE) {
        text_add(out, "\"", 1);
        text_add(out, n->text, n->len);
        text_add(out, "\"\n", 2);
        return;
    }
    text_add(out, n->name, -1);
    for (a = n->attrs; a; a = a->next) text_printf(out, " %s=%s", a->name, a->value);
    text_add(out, "\n", 1);
    for (c = n->first; c; c = c->next) html_dump(c, depth + 1, out);
}
