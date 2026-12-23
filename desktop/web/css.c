#include "css.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* What the elements look like when a page says nothing */
static const char defaults[] =
    "head,script,style,title,meta,link,base,template,noscript,iframe,svg,video,option,select{display:none}"
    "noscript{display:block}"
    "html,body,address,article,aside,blockquote,center,dd,details,dir,div,dl,dt,fieldset,figcaption,figure,footer,form,h1,h2,h3,h4,"
    "h5,h6,header,hr,main,menu,nav,ol,p,pre,section,summary,ul{display:block}"
    "body{margin:8px;line-height:1.3}"
    "p,dl,ul,ol,menu,dir,pre,blockquote,figure{margin-top:1em;margin-bottom:1em}"
    "ul ul,ul ol,ol ul,ol ol{margin-top:0;margin-bottom:0}"
    "blockquote,figure{margin-left:40px;margin-right:40px}dd{margin-left:40px}"
    "ul,ol,menu,dir{padding-left:36px}li{display:list-item}ul{list-style-type:disc}ol{list-style-type:decimal}"
    "ul ul,ol ul{list-style-type:circle}ul ul ul,ol ul ul,ul ol ul,ol ol ul{list-style-type:square}"
    "h1{font-size:32px;margin:.6em 0}h2{font-size:24px;margin:.75em 0}h3{font-size:20px;margin:.9em 0}h4{margin:1.2em 0}"
    "h5{font-size:14px;margin:1.5em 0}h6{font-size:14px;margin:1.6em 0}h1,h2,h3,h4,h5,h6,b,strong,th,dt,summary{font-weight:bold}"
    "i,em,cite,var,dfn,address{font-style:italic}code,kbd,samp,tt,pre,textarea{font-family:monospace}pre{white-space:pre}"
    "a:link{color:#0b57a4;text-decoration:underline}u,ins{text-decoration:underline}s,strike,del{text-decoration:line-through}"
    "small,sub,sup{font-size:14px}big{font-size:20px}sub{vertical-align:sub}sup{vertical-align:super}mark{background:#fdf08a}"
    "center{text-align:center}hr{border-top:1px solid #a8aeb4;margin:.6em 0;height:0}"
    "table{display:table;text-align:left}caption{display:table-caption;text-align:center}tr{display:table-row}"
    "thead,tbody,tfoot{display:table-row-group}td,th{display:table-cell;vertical-align:middle}th{text-align:center}"
    "fieldset{border:1px solid #a8aeb4;padding:8px;margin:0 2px}img,input,button,textarea{display:inline-block}";

/* ---- rules ---- */

enum {
    P_COLOR, P_BG, P_SIZE, P_WEIGHT, P_STYLE, P_FAMILY, P_ALIGN, P_DECORATION, P_DISPLAY, P_SPACE, P_LIST, P_LINE, P_VALIGN, P_WIDTH,
    P_MAX_WIDTH, P_HEIGHT, P_VISIBILITY, P_FLOAT, P_SPACING,
    P_MARGIN, P_PADDING = P_MARGIN + 4, P_BORDER = P_PADDING + 4, P_BORDER_STYLE = P_BORDER + 4, P_BORDER_COLOR = P_BORDER_STYLE + 4,
    P_COUNT = P_BORDER_COLOR + 4
};
enum { U_NUMBER, U_PX, U_EM, U_REM, U_PERCENT, U_WORD, U_COLOR, U_AUTO, U_INHERIT };    /* numbers in thousandths */

struct decl { unsigned char prop, unit, important; int v; struct decl *next; };

struct simple {                         /* what one element must be */
    int tag;                            /* TAG_NONE: any */
    const char *name, *id;
    const char *classes[4];
    const char *attr, *value;           /* value NULL: only present */
    int first, last, link;
    char relation;                      /* to the simple before it: ' ' or '>' */
};

struct rule {
    struct simple part[6];
    int n, weight, order;
    struct decl *decls;
    struct rule *next;                  /* in its bucket */
};

#define TEXT_MAX (1 << 20)              /* bytes of style sheets, and rules, that a page can have; more is ignored */
#define RULES_MAX 10000

struct sheet {
    struct arena mem;
    int text;
    int view_width, order, origin;
    struct rule *by_tag[TAG_OTHER + 1], *by_key[64], *any;
};

static unsigned hash(const char *s)
{
    unsigned h = 0;
    while (*s) h = h * 31 + (unsigned char)*s++;
    return (h ^ h >> 6) & 63;
}

/* ---- values ---- */

static const struct { const char *name; color c; } colors[] = {
    { "black", 0 }, { "white", 0xffffff }, { "red", 0xff0000 }, { "green", 0x008000 }, { "blue", 0x0000ff }, { "yellow", 0xffff00 },
    { "gray", 0x808080 }, { "grey", 0x808080 }, { "silver", 0xc0c0c0 }, { "maroon", 0x800000 }, { "olive", 0x808000 }, { "lime", 0x00ff00 },
    { "aqua", 0x00ffff }, { "cyan", 0x00ffff }, { "teal", 0x008080 }, { "navy", 0x000080 }, { "fuchsia", 0xff00ff }, { "magenta", 0xff00ff },
    { "purple", 0x800080 }, { "orange", 0xffa500 }, { "pink", 0xffc0cb }, { "brown", 0xa52a2a }, { "gold", 0xffd700 }, { "beige", 0xf5f5dc },
    { "ivory", 0xfffff0 }, { "khaki", 0xf0e68c }, { "coral", 0xff7f50 }, { "tomato", 0xff6347 }, { "salmon", 0xfa8072 }, { "crimson", 0xdc143c },
    { "indigo", 0x4b0082 }, { "violet", 0xee82ee }, { "orchid", 0xda70d6 }, { "plum", 0xdda0dd }, { "lavender", 0xe6e6fa }, { "tan", 0xd2b48c },
    { "chocolate", 0xd2691e }, { "sienna", 0xa0522d }, { "wheat", 0xf5deb3 }, { "linen", 0xfaf0e6 }, { "snow", 0xfffafa }, { "azure", 0xf0ffff },
    { "turquoise", 0x40e0d0 }, { "skyblue", 0x87ceeb }, { "steelblue", 0x4682b4 }, { "royalblue", 0x4169e1 }, { "lightblue", 0xadd8e6 },
    { "darkblue", 0x00008b }, { "lightgreen", 0x90ee90 }, { "darkgreen", 0x006400 }, { "seagreen", 0x2e8b57 }, { "forestgreen", 0x228b22 },
    { "lightgray", 0xd3d3d3 }, { "lightgrey", 0xd3d3d3 }, { "darkgray", 0xa9a9a9 }, { "darkgrey", 0xa9a9a9 }, { "dimgray", 0x696969 },
    { "whitesmoke", 0xf5f5f5 }, { "gainsboro", 0xdcdcdc }, { "darkred", 0x8b0000 }, { "firebrick", 0xb22222 }, { "darkorange", 0xff8c00 },
    { "lightyellow", 0xffffe0 }, { "slategray", 0x708090 }, { "darkslategray", 0x2f4f4f }, { "aliceblue", 0xf0f8ff }, { "ghostwhite", 0xf8f8ff },
    { "hotpink", 0xff69b4 }, { "limegreen", 0x32cd32 }, { "dodgerblue", 0x1e90ff }, { "rebeccapurple", 0x663399 }
};

static int hex(int c) { return isdigit(c) ? c - '0' : isxdigit(c) ? (c | 32) - 'a' + 10 : -1; }

#define NUMBER_MAX 1000000000

/* A number in thousandths, below NUMBER_MAX; returns its length */
static int number(const char *s, int len, int *out)
{
    int i = 0, v = 0, frac = 1000, neg = 0, digits = 0;
    if (i < len && (s[i] == '-' || s[i] == '+')) neg = s[i++] == '-';
    for (; i < len && isdigit((unsigned char)s[i]); i++, digits++)
        if (v < 100000) v = v * 10 + s[i] - '0';
    v *= 1000;
    if (i + 1 < len && s[i] == '.' && isdigit((unsigned char)s[i + 1]))
        for (i++; i < len && isdigit((unsigned char)s[i]); i++, digits++) v += (s[i] - '0') * (frac /= 10);
    *out = neg ? -v : v;
    return digits ? i : 0;
}

static int within(long long v, int most) { return v < -most ? -most : v > most ? most : (int)v; }

int css_color(const char *s, int len, color *out)
{
    unsigned i;
    int k, d[8];

    if (len > 1 && s[0] == '#') {
        for (k = 1; k < len && k <= 8; k++)
            if ((d[k - 1] = hex((unsigned char)s[k])) < 0) return 0;
        if (len == 4 || len == 5) *out = RGB(d[0] * 17, d[1] * 17, d[2] * 17);
        else if (len == 7 || len == 9) *out = RGB(d[0] * 16 + d[1], d[2] * 16 + d[3], d[4] * 16 + d[5]);
        else return 0;
        return 1;
    }
    if (len > 5 && !strncmp(s, "rgb", 3)) {
        int v[4] = { 0, 0, 0, 1000 }, at = 3 + (s[3] == 'a') + 1;
        for (k = 0; k < 4; k++) {
            int n;
            while (at < len && (s[at] == ' ' || s[at] == ',' || s[at] == '/')) at++;
            n = number(s + at, len - at, &v[k]);
            if (!n) break;
            at += n;
            if (at < len && s[at] == '%') at++, v[k] = k < 3 ? within(v[k] * 255ll / 100, 255000) : v[k] / 100;
        }
        if (k < 3) return 0;
        for (k = 0; k < 3; k++) v[k] = v[k] < 0 ? 0 : v[k] > 255000 ? 255 : v[k] / 1000;
        *out = RGB(v[0], v[1], v[2]);
        if (v[3] < 1000) *out = gfx_mix(0xffffff, *out, v[3] < 0 ? 0 : v[3] * 256 / 1000);      /* as if on white */
        return v[3] <= 0 ? 2 : 1;
    }
    if (len == 11 && !strncmp(s, "transparent", 11)) return 2;
    for (i = 0; i < sizeof colors / sizeof *colors; i++)
        if ((int)strlen(colors[i].name) == len && !memcmp(colors[i].name, s, (size_t)len)) {
            *out = colors[i].c;
            return 1;
        }
    return 0;
}

static int word_is(const char *s, int len, const char *w) { return (int)strlen(w) == len && !strncmp(s, w, (size_t)len); }

static int word_in(const char *s, int len, const char *const *words)    /* index or -1 */
{
    int i;
    for (i = 0; words[i]; i++)
        if (word_is(s, len, words[i])) return i;
    return -1;
}

/* One word of a value: length, number, colour */
static int value(const char *s, int len, struct decl *d)
{
    int n = number(s, len, &d->v);
    color c = 0;
    if (n) {
        s += n;
        len -= n;
        d->unit = U_PX;
        if (!len) d->unit = U_NUMBER;
        else if (word_is(s, len, "px")) d->unit = U_PX;
        else if (word_is(s, len, "em")) d->unit = U_EM;
        else if (word_is(s, len, "rem")) d->unit = U_REM;
        else if (word_is(s, len, "%")) d->unit = U_PERCENT;
        else if (word_is(s, len, "pt")) d->v = within(d->v / 3 * 4ll, NUMBER_MAX);
        else if (word_is(s, len, "ex") || word_is(s, len, "ch")) d->v /= 2, d->unit = U_EM;
        else if (word_is(s, len, "in")) d->v = within(d->v * 96ll, NUMBER_MAX);
        else if (word_is(s, len, "cm")) d->v = within(d->v / 254 * 9600ll, NUMBER_MAX);
        else if (word_is(s, len, "mm")) d->v = within(d->v / 254 * 960ll, NUMBER_MAX);
        else return 0;
        return 1;
    }
    if (word_is(s, len, "auto")) d->unit = U_AUTO;
    else if (word_is(s, len, "inherit")) d->unit = U_INHERIT;
    else if ((n = css_color(s, len, &c)) != 0) d->unit = U_COLOR, d->v = n == 2 ? -1 : (int)c;
    else return 0;
    return 1;
}

/* ---- parsing ---- */

struct in { const char *s, *end; };

static void blanks(struct in *p)
{
    for (;;) {
        while (p->s < p->end && isspace((unsigned char)*p->s)) p->s++;
        if (p->end - p->s < 2 || p->s[0] != '/' || p->s[1] != '*') return;
        for (p->s += 2; p->s < p->end && !(p->s[0] == '*' && p->end - p->s > 1 && p->s[1] == '/'); p->s++) {}
        p->s = p->end - p->s > 1 ? p->s + 2 : p->end;
    }
}

static void add_decl(struct sheet *s, struct decl **list, int prop, const struct decl *v)
{
    struct decl *d = arena_get(&s->mem, sizeof *d);
    *d = *v;
    d->prop = (unsigned char)prop;
    d->next = *list;                    /* reversed; turned round at the end */
    *list = d;
}

static const char *const edges[] = { "top", "right", "bottom", "left", NULL };
static const char *const border_styles[] = { "none", "hidden", "solid", "dashed", "dotted", "double", "groove", "ridge", "inset", "outset", NULL };
static const char *const displays[] = { "none", "inline", "block", "inline-block", "list-item", "table", "table-row-group", "table-row",
                                        "table-cell", "table-caption", "flex", "grid", "inline-flex", "flow-root", "table-header-group",
                                        "table-footer-group", "inline-table", "contents", NULL };
static const unsigned char display_of[] = { D_NONE, D_INLINE, D_BLOCK, D_INLINE_BLOCK, D_LIST_ITEM, D_TABLE, D_ROW_GROUP, D_ROW, D_CELL,
                                            D_CAPTION, D_BLOCK, D_BLOCK, D_INLINE_BLOCK, D_BLOCK, D_ROW_GROUP, D_ROW_GROUP, D_TABLE, D_BLOCK };

static int border_word(const char *w, int len, struct decl *d, int *what)
{
    int k = word_in(w, len, border_styles);
    memset(d, 0, sizeof *d);
    if (k >= 0) {
        d->unit = U_WORD;
        d->v = k > 1;
        *what = P_BORDER_STYLE;
    } else if (word_is(w, len, "thin") || word_is(w, len, "medium") || word_is(w, len, "thick")) {
        d->unit = U_PX;
        d->v = *w == 'm' ? 3000 : w[2] == 'i' && len == 4 ? 1000 : 5000;
        *what = P_BORDER;
    } else if (value(w, len, d)) {
        *what = d->unit == U_COLOR ? P_BORDER_COLOR : P_BORDER;
    } else {
        return 0;
    }
    return 1;
}

static void declaration(struct sheet *s, struct decl **list, const char *name, int nlen, const char *v, int len)
{
    static const struct { const char *name; int prop; const char *words[12]; unsigned char codes[12]; } wordy[] = {
        { "font-style", P_STYLE, { "normal", "italic", "oblique" }, { 0, 1, 1 } },
        { "text-align", P_ALIGN, { "left", "center", "right", "justify", "start", "end", "-moz-center" },
          { ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT, ALIGN_LEFT, ALIGN_LEFT, ALIGN_RIGHT, ALIGN_CENTER } },
        { "white-space", P_SPACE, { "normal", "pre", "nowrap", "pre-wrap", "pre-line" }, { WS_NORMAL, WS_PRE, WS_NOWRAP, WS_PRE_WRAP, WS_PRE_WRAP } },
        { "list-style-type", P_LIST, { "none", "disc", "circle", "square", "decimal", "lower-alpha", "lower-latin", "upper-alpha", "lower-roman",
          "upper-roman" }, { LIST_NONE, LIST_DISC, LIST_CIRCLE, LIST_SQUARE, LIST_DECIMAL, LIST_ALPHA, LIST_ALPHA, LIST_UPPER_ALPHA, LIST_ROMAN,
          LIST_UPPER_ROMAN } },
        { "vertical-align", P_VALIGN, { "baseline", "sub", "super", "top", "middle", "bottom", "text-top", "text-bottom" },
          { V_BASELINE, V_SUB, V_SUPER, V_TOP, V_MIDDLE, V_BOTTOM, V_TOP, V_BOTTOM } },
        { "visibility", P_VISIBILITY, { "visible", "hidden", "collapse" }, { 0, 1, 1 } },
        { "float", P_FLOAT, { "none", "left", "right" }, { 0, 1, 2 } }
    };
    static const struct { const char *name; int prop; } plain[] = {
        { "color", P_COLOR }, { "background-color", P_BG }, { "font-size", P_SIZE }, { "line-height", P_LINE }, { "width", P_WIDTH },
        { "max-width", P_MAX_WIDTH }, { "height", P_HEIGHT }, { "border-spacing", P_SPACING }
    };
    struct decl d;
    const char *w[12];
    int wlen[12], n = 0, i, k, important = 0;
    char lower[24];
    static char text[400];

    if (nlen >= (int)sizeof lower || nlen < 1) return;
    for (i = 0; i < nlen; i++) lower[i] = (char)tolower((unsigned char)name[i]);
    lower[nlen] = 0;
    if (len >= (int)sizeof text) len = (int)sizeof text - 1;
    for (i = 0; i < len; i++) text[i] = (char)tolower((unsigned char)v[i]);
    text[len] = 0;
    v = text;
    for (i = 0; i < len;) {             /* words; parentheses hold together */
        int from, depth = 0;
        while (i < len && (isspace((unsigned char)v[i]) || v[i] == ',')) i++;
        if (i == len) break;
        from = i;
        for (; i < len && (depth || !(isspace((unsigned char)v[i]) || v[i] == ',')); i++) depth += v[i] == '(' ? 1 : v[i] == ')' ? -1 : 0;
        if (v[from] == '!') {
            important = strstr(v + from, "important") != NULL;
            break;
        }
        if (n < 12) w[n] = v + from, wlen[n++] = i - from;
    }
    if (n && wlen[n - 1] > 10 && !strncmp(w[n - 1] + wlen[n - 1] - 10, "!important", 10)) wlen[n - 1] -= 10, important = 1;
    if (!n) return;
    memset(&d, 0, sizeof d);
    d.important = (unsigned char)important;
#define PUT(p) add_decl(s, list, (p), &d)
    for (i = 0; i < (int)(sizeof plain / sizeof *plain); i++)
        if (!strcmp(lower, plain[i].name)) {
            static const char *const sizes[] = { "small", "medium", "large", "x-large", "xx-large", "x-small", "xx-small", "smaller", "larger", NULL };
            static const short px[] = { 14, 16, 20, 24, 32, 12, 10, -833, -1200 };
            if (plain[i].prop == P_SIZE && (k = word_in(w[0], wlen[0], sizes)) >= 0) {
                d.unit = px[k] < 0 ? U_EM : U_PX;
                d.v = px[k] < 0 ? -px[k] : px[k] * 1000;
            } else if (word_is(w[0], wlen[0], "normal") || word_is(w[0], wlen[0], "none")) {
                d.unit = U_AUTO;
            } else if (!value(w[0], wlen[0], &d)) {
                return;
            }
            d.important = (unsigned char)important;
            PUT(plain[i].prop);
            return;
        }
    for (i = 0; i < (int)(sizeof wordy / sizeof *wordy); i++)
        if (!strcmp(lower, wordy[i].name)) {
            if (word_is(w[0], wlen[0], "inherit")) d.unit = U_INHERIT;
            else {
                if ((k = word_in(w[0], wlen[0], wordy[i].words)) < 0) return;
                d.unit = U_WORD;
                d.v = wordy[i].codes[k];
            }
            PUT(wordy[i].prop);
            return;
        }
    d.unit = U_WORD;
    if (!strcmp(lower, "display")) {
        if ((k = word_in(w[0], wlen[0], displays)) < 0) return;
        d.v = display_of[k];
        PUT(P_DISPLAY);
    } else if (!strcmp(lower, "font-weight")) {
        if (number(w[0], wlen[0], &d.v)) d.v = d.v >= 600000;
        else d.v = word_is(w[0], wlen[0], "bold") || word_is(w[0], wlen[0], "bolder");
        PUT(P_WEIGHT);
    } else if (!strcmp(lower, "font-family")) {
        d.v = strstr(v, "mono") || strstr(v, "courier") || strstr(v, "consolas");
        PUT(P_FAMILY);
    } else if (!strncmp(lower, "text-decoration", 15)) {
        d.v = (strstr(v, "underline") ? 1 : 0) | (strstr(v, "line-through") ? 2 : 0);
        PUT(P_DECORATION);
    } else if (!strcmp(lower, "list-style")) {
        for (i = 0; i < n; i++) declaration(s, list, "list-style-type", 15, w[i], wlen[i]);
    } else if (!strcmp(lower, "background")) {
        color c = 0;
        for (i = 0; i < n; i++)
            if ((k = css_color(w[i], wlen[i], &c)) != 0 || word_is(w[i], wlen[i], "none")) {
                d.unit = U_COLOR;
                d.v = k == 1 ? (int)c : -1;
                PUT(P_BG);
                return;
            }
    } else if (!strcmp(lower, "font")) {        /* [style] [weight] size[/line] family */
        struct decl size = d;
        static char copy[400];
        strcpy(copy, v);                        /* the calls below use the scratch text */
        for (i = 0; i < n; i++) {
            const char *slash = memchr(w[i], '/', (size_t)wlen[i]);
            int m = slash ? (int)(slash - w[i]) : wlen[i];
            if (word_is(w[i], wlen[i], "bold")) d.v = 1, PUT(P_WEIGHT);
            else if (word_is(w[i], wlen[i], "italic")) d.v = 1, PUT(P_STYLE);
            else if (value(w[i], m, &size) && size.unit != U_NUMBER) {
                size.important = (unsigned char)important;
                add_decl(s, list, P_SIZE, &size);
                d.v = strstr(copy, "mono") || strstr(copy, "courier");
                PUT(P_FAMILY);
                return;
            }
        }
    } else if (!strncmp(lower, "margin", 6) || !strncmp(lower, "padding", 7)) {
        int margin = lower[0] == 'm', base = margin ? P_MARGIN : P_PADDING, at = margin ? 6 : 7;
        struct decl e[4];
        for (i = 0; i < n && i < 4; i++) {
            if (!value(w[i], wlen[i], &d) || d.unit == U_COLOR) return;
            if (d.unit == U_NUMBER && d.v) return;
            d.important = (unsigned char)important;
            e[i] = d;
        }
        if (lower[at] == '-') {
            if ((k = word_in(lower + at + 1, nlen - at - 1, edges)) >= 0) d = e[0], PUT(base + k);
            return;
        }
        if (lower[at]) return;
        for (k = 0; k < 4; k++) {
            int from = n == 1 ? 0 : n == 2 ? k & 1 : n == 3 ? (k == 3 ? 1 : k) : k;
            d = e[from];
            PUT(base + k);
        }
    } else if (!strncmp(lower, "border", 6)) {
        /* border[-EDGE][-width|-style|-color] */
        const char *p = lower + 6;
        int edge = -1, what;
        if (!strcmp(p, "-radius") || !strcmp(p, "-collapse") || !strcmp(p, "-image")) return;
        for (k = 0; k < 4 && *p == '-'; k++) {
            int m = (int)strlen(edges[k]);
            if (!strncmp(p + 1, edges[k], (size_t)m) && (!p[1 + m] || p[1 + m] == '-')) {
                edge = k;
                p += 1 + m;
                break;
            }
        }
        for (k = 0; k < 4; k++) {
            if (edge >= 0 && k != edge) continue;
            if (*p) {                   /* one aspect, up to four values */
                i = edge >= 0 || n == 1 ? 0 : n == 2 ? k & 1 : n == 3 ? (k == 3 ? 1 : k) : k;
                if (!border_word(w[i], wlen[i], &d, &what)) continue;
                d.important = (unsigned char)important;
                PUT(what + k);
            } else {
                struct decl none = d;
                none.unit = U_WORD;
                none.v = 0;
                add_decl(s, list, P_BORDER_STYLE + k, &none);
                for (i = 0; i < n; i++) {
                    if (word_is(w[i], wlen[i], "0")) continue;
                    if (!border_word(w[i], wlen[i], &d, &what)) continue;
                    d.important = (unsigned char)important;
                    PUT(what + k);
                }
            }
        }
    }
#undef PUT
}

/* Declarations up to the closing brace or the end */
static struct decl *declarations(struct sheet *s, struct in *p)
{
    struct decl *list = NULL, *turned = NULL;
    for (;;) {
        const char *name, *v, *stop;
        int nlen, depth = 0;
        blanks(p);
        if (p->s >= p->end || *p->s == '}') break;
        if (*p->s == ';') {
            p->s++;
            continue;
        }
        name = p->s;
        while (p->s < p->end && *p->s != ':' && *p->s != ';' && *p->s != '}') p->s++;
        nlen = (int)(p->s - name);
        while (nlen && isspace((unsigned char)name[nlen - 1])) nlen--;
        if (p->s >= p->end || *p->s != ':') continue;
        p->s++;
        blanks(p);
        v = p->s;
        for (; p->s < p->end; p->s++) {
            if (*p->s == '"' || *p->s == '\'') {
                char q = *p->s++;
                while (p->s < p->end && *p->s != q) p->s++;
                if (p->s >= p->end) break;
            } else if (*p->s == '(') depth++;
            else if (*p->s == ')') depth--;
            else if ((*p->s == ';' && depth <= 0) || *p->s == '}') break;
        }
        stop = p->s;
        declaration(s, &list, name, nlen, v, (int)(stop - v));
    }
    if (p->s < p->end) p->s++;
    while (list) {
        struct decl *next = list->next;
        list->next = turned;
        turned = list;
        list = next;
    }
    return turned;
}

static const char *ident(struct sheet *s, struct in *p, int lower)
{
    const char *from = p->s;
    char *t;
    int i, n;
    while (p->s < p->end && (isalnum((unsigned char)*p->s) || *p->s == '-' || *p->s == '_' || (*p->s & 0x80))) p->s++;
    n = (int)(p->s - from);
    t = arena_text(&s->mem, from, n);
    if (lower) for (i = 0; i < n; i++) t[i] = (char)tolower((unsigned char)t[i]);
    return t;
}

static int tag_number(const char *name)
{
    static const char *const names[] = {
        "",
#define CSS_NAME(name) #name,
        HTML_TAGS(CSS_NAME)
    };
    int i;
    for (i = 1; i < TAG_OTHER; i++)
        if (!strcmp(names[i], name)) return i;
    return TAG_OTHER;
}

/* One selector; p stops at ',' or '{'. 0 if it can never match, or is not understood. */
static int selector(struct sheet *s, struct in *p, struct rule *r)
{
    struct simple *part = &r->part[0];
    int good = 1, any = 0;
    char relation = ' ';

    memset(r, 0, sizeof *r);
    r->n = 1;
    for (;;) {
        const char *before = p->s;
        int gap, c;
        blanks(p);
        gap = p->s != before;
        c = p->s < p->end ? *p->s : '{';
        if (c == ',' || c == '{') return good && any;
        if (c == '>') {
            relation = '>';
            p->s++;
            gap = 1;
            blanks(p);
        } else if (c == '+' || c == '~') {
            good = 0;
            p->s++;
            continue;
        }
        if (gap && any) {
            if (r->n == 6) good = 0, r->n--;
            part = &r->part[r->n++];
            memset(part, 0, sizeof *part);
            part->relation = relation;
        }
        relation = ' ';
        any = 1;
        if (p->s >= p->end) return 0;
        c = *p->s;
        if (c == '*') {
            p->s++;
        } else if (c == '#') {
            p->s++;
            part->id = ident(s, p, 0);
            r->weight += 10000;
        } else if (c == '.') {
            int k = 0;
            p->s++;
            while (k < 3 && part->classes[k]) k++;
            part->classes[k] = ident(s, p, 0);
            r->weight += 100;
        } else if (c == '[') {
            p->s++;
            blanks(p);
            part->attr = ident(s, p, 1);
            blanks(p);
            if (p->s < p->end && *p->s == '=') {
                char q;
                const char *from;
                p->s++;
                q = p->s < p->end ? *p->s : 0;
                if (q == '"' || q == '\'') p->s++;
                else q = ']';
                from = p->s;
                while (p->s < p->end && *p->s != q) p->s++;
                part->value = arena_text(&s->mem, from, (int)(p->s - from));
            } else if (p->s < p->end && *p->s != ']') {
                good = 0;
            }
            while (p->s < p->end && *p->s != ']' && *p->s != '{') p->s++;
            if (p->s < p->end && *p->s == ']') p->s++;
            r->weight += 100;
        } else if (c == ':') {
            const char *name;
            p->s++;
            if (p->s < p->end && *p->s == ':') p->s++, good = 0;
            name = ident(s, p, 1);
            if (!strcmp(name, "first-child")) part->first = 1;
            else if (!strcmp(name, "last-child")) part->last = 1;
            else if (!strcmp(name, "link") || !strcmp(name, "any-link")) part->link = 1;
            else if (strcmp(name, "root")) good = 0;
            else part->tag = TAG_html, part->name = "html";
            if (p->s < p->end && *p->s == '(') while (p->s < p->end && *p->s++ != ')') {}
            r->weight += 100;
        } else if (isalpha(c)) {
            part->name = ident(s, p, 1);
            part->tag = tag_number(part->name);
            r->weight += 1;
        } else {
            good = 0;
            p->s++;
        }
    }
}

static void file_rule(struct sheet *s, const struct rule *r, struct decl *decls)
{
    struct rule *n, **bucket;
    const struct simple *last = &r->part[r->n - 1];
    if (s->order >= RULES_MAX) return;
    n = arena_get(&s->mem, sizeof *n);
    *n = *r;
    n->decls = decls;
    n->order = s->order++;
    n->weight += s->origin * 1000000;
    bucket = last->id ? &s->by_key[hash(last->id)] : last->classes[0] ? &s->by_key[hash(last->classes[0])] :
             last->tag ? &s->by_tag[last->tag] : &s->any;
    n->next = *bucket;
    *bucket = n;
}

static void skip_block(struct in *p)            /* after its opening brace */
{
    int depth = 1;
    for (; p->s < p->end && depth; p->s++) depth += *p->s == '{' ? 1 : *p->s == '}' ? -1 : 0;
}

/* Does a condition of @media hold? */
static int media(const struct sheet *s, const char *q, int len)
{
    static const char *const wants[] = { "min-width:", "max-width:" };
    char t[200];
    int i, k = 0;
    if (len > 199) return 0;
    for (i = 0; i < len; i++)
        if (!isspace((unsigned char)q[i])) t[k++] = (char)tolower((unsigned char)q[i]);
    t[k] = 0;
    if (strstr(t, "print") || strstr(t, "not") || strstr(t, "dark") || strstr(t, "speech")) return 0;
    for (i = 0; i < 2; i++) {
        const char *p = strstr(t, wants[i]);
        struct decl d;
        int px;
        if (!p) continue;
        p += 10;
        if (!value(p, (int)strcspn(p, ")"), &d)) return 0;
        px = (int)(d.unit == U_EM || d.unit == U_REM ? d.v * 16ll / 1000 : d.v / 1000);
        if (i ? s->view_width > px : s->view_width < px) return 0;
    }
    return !strchr(t, '(') || strstr(t, "width:") || strstr(t, "light");
}

static void rules(struct sheet *s, struct in *p)
{
    for (;;) {
        static struct rule found[100];
        int n = 0;
        struct decl *decls;
        blanks(p);
        if (p->s >= p->end) return;
        if (*p->s == '}') {
            p->s++;
            continue;
        }
        if (p->end - p->s >= 4 && !strncmp(p->s, "<!--", 4)) {
            p->s += 4;
            continue;
        }
        if (p->end - p->s >= 3 && !strncmp(p->s, "-->", 3)) {
            p->s += 3;
            continue;
        }
        if (*p->s == '@') {
            const char *from = p->s;
            while (p->s < p->end && *p->s != '{' && *p->s != ';') p->s++;
            if (p->s >= p->end || *p->s++ == ';') continue;
            if (p->s - from > 7 && !strncmp(from, "@media", 6) && media(s, from + 6, (int)(p->s - from) - 7)) continue;     /* its rules follow */
            skip_block(p);
            continue;
        }
        for (;;) {
            struct rule r;
            if (selector(s, p, &r) && n < 100) found[n++] = r;
            if (p->s >= p->end || *p->s == '{') break;
            p->s++;
        }
        if (p->s < p->end) p->s++;
        decls = declarations(s, p);
        while (n-- && decls) file_rule(s, &found[n], decls);
    }
}

static struct in input(struct sheet *s, const char *text, int len)
{
    struct in p;
    if (len > TEXT_MAX - s->text) len = TEXT_MAX - s->text;
    s->text += len;
    p.s = text;
    p.end = text + len;
    return p;
}

void css_add(struct sheet *s, const char *text, int len)
{
    struct in p = input(s, text, len);
    rules(s, &p);
}

struct sheet *css_new(int view_width)
{
    struct sheet *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->view_width = view_width;
    css_add(s, defaults, (int)sizeof defaults - 1);
    s->origin = 1;
    return s;
}

void css_free(struct sheet *s)
{
    if (!s) return;
    arena_free(&s->mem);
    free(s);
}

/* ---- matching ---- */

static int has_class(const struct node *n, const char *c)
{
    const char *p = node_attr(n, "class");
    size_t len = strlen(c);
    while (p && *p) {
        while (isspace((unsigned char)*p)) p++;
        if (!strncmp(p, c, len) && (!p[len] || isspace((unsigned char)p[len]))) return 1;
        while (*p && !isspace((unsigned char)*p)) p++;
    }
    return 0;
}

static int fits(const struct node *n, const struct simple *p)
{
    const char *v;
    int i;
    if (p->tag && (p->tag != n->tag || (p->tag == TAG_OTHER && strcmp(p->name, n->name)))) return 0;
    if (p->id && (!(v = node_attr(n, "id")) || strcmp(v, p->id))) return 0;
    for (i = 0; i < 4 && p->classes[i]; i++)
        if (!has_class(n, p->classes[i])) return 0;
    if (p->attr && (!(v = node_attr(n, p->attr)) || (p->value && strcmp(v, p->value)))) return 0;
    if (p->link && !(n->tag == TAG_a && node_attr(n, "href"))) return 0;
    if (p->first && n->parent) {
        const struct node *c = n->parent->first;
        while (c && c->tag == TAG_NONE) c = c->next;
        if (c != n) return 0;
    }
    if (p->last) {
        const struct node *c = n->next;
        while (c && c->tag == TAG_NONE) c = c->next;
        if (c) return 0;
    }
    return 1;
}

/* 1: yes. 0: no, but the same part may match further up. -1: no, and none further up can, because
 * the parts before it ran out of ancestors; without this difference every combination would be tried. */
static int matches(const struct node *n, const struct rule *r, int part)
{
    int k = 0;
    if (!fits(n, &r->part[part])) return 0;
    if (!part) return 1;
    if (r->part[part].relation == '>') return n->parent ? matches(n->parent, r, part - 1) : -1;
    for (n = n->parent; n && !k; n = n->parent) k = matches(n, r, part - 1);
    return k ? k : -1;
}

#define MAX_MATCH 128

static int collect(const struct node *n, struct rule *r, const struct rule **out, int count)
{
    for (; r; r = r->next) {
        int i;
        if (count == MAX_MATCH || matches(n, r, r->n - 1) <= 0) continue;
        for (i = count++; i > 0 && (out[i - 1]->weight > r->weight || (out[i - 1]->weight == r->weight && out[i - 1]->order > r->order)); i--)
            out[i] = out[i - 1];
        out[i] = r;
    }
    return count;
}

/* ---- computing ---- */

int length_px(struct length l, int whole)
{
    if (l.is_auto) return 0;
    return l.percent ? within((long long)whole * l.v / 10000, LENGTH_MAX) : l.v;
}

static struct length to_length(const struct decl *d, int size)
{
    struct length l;
    l.percent = d->unit == U_PERCENT;
    l.is_auto = d->unit == U_AUTO;
    l.v = d->unit == U_PERCENT ? d->v / 10 : within((d->unit == U_EM ? (long long)d->v * size : d->unit == U_REM ? d->v * 16ll : d->v) / 1000, LENGTH_MAX);
    return l;
}

static void apply(struct style *st, const struct style *up, const struct decl *d)
{
    int p = d->prop;
    if (d->unit == U_INHERIT) {
        if (p == P_COLOR) st->fg = up->fg;
        else if (p == P_BG) st->bg = up->bg, st->has_bg = up->has_bg;
        else if (p == P_ALIGN) st->align = up->align;
        return;
    }
    if (p >= P_BORDER_COLOR) {
        if (d->unit == U_COLOR) st->border_color[p - P_BORDER_COLOR] = d->v < 0 ? 0xffffff : (color)d->v;
    } else if (p >= P_BORDER_STYLE) {
        int k = p - P_BORDER_STYLE;
        if (!d->v) st->border[k] = 0;
        else if (!st->border[k]) st->border[k] = 3;     /* "medium", until a width comes */
    } else if (p >= P_BORDER) {
        int w = to_length(d, st->size).v;
        st->border[p - P_BORDER] = (unsigned char)(w < 0 ? 0 : w > 50 ? 50 : w == 0 && d->v > 0 ? 1 : w);
    } else if (p >= P_PADDING) {
        struct length l = to_length(d, st->size);
        if (l.v >= 0 && !l.is_auto) st->padding[p - P_PADDING] = l;
    } else if (p >= P_MARGIN) {
        st->margin[p - P_MARGIN] = to_length(d, st->size);
    } else switch (p) {
    case P_COLOR: if (d->unit == U_COLOR && d->v >= 0) st->fg = (color)d->v; break;
    case P_BG:
        if (d->unit != U_COLOR) break;
        st->has_bg = d->v >= 0;
        st->bg = (color)d->v;
        break;
    case P_SIZE: break;                                 /* done before the others */
    case P_WEIGHT: st->bold = (unsigned char)d->v; break;
    case P_STYLE: st->italic = (unsigned char)d->v; break;
    case P_FAMILY: st->mono = (unsigned char)d->v; break;
    case P_ALIGN: st->align = (unsigned char)d->v; break;
    case P_DECORATION: st->underline = d->v & 1; st->strike = d->v >> 1; break;
    case P_DISPLAY: st->display = (unsigned char)d->v; break;
    case P_SPACE: st->space = (unsigned char)d->v; break;
    case P_LIST: st->list = (unsigned char)d->v; break;
    case P_LINE:
        if (d->v < 0) break;
        if (d->unit == U_AUTO) st->line_height = 0;
        else if (d->unit == U_NUMBER || d->unit == U_EM) st->line_height = (short)(d->v / 10 > 1000 ? 1000 : d->v / 10);
        else if (d->unit == U_PERCENT) st->line_height = (short)(d->v / 1000 > 1000 ? 1000 : d->v / 1000);
        else st->line_height = (short)-(d->v / 1000 > 500 ? 500 : d->v / 1000);
        break;
    case P_VALIGN: st->valign = (unsigned char)d->v; break;
    case P_WIDTH: if (d->v >= 0) st->width = to_length(d, st->size); break;
    case P_MAX_WIDTH: if (d->v >= 0) st->max_width = to_length(d, st->size); break;
    case P_HEIGHT: if (d->v >= 0) st->height = to_length(d, st->size); break;
    case P_VISIBILITY: st->hidden = (unsigned char)d->v; break;
    case P_FLOAT: st->floating = (unsigned char)d->v; break;
    case P_SPACING: st->cell_spacing = (short)(d->v < 0 ? 0 : within(d->v / 1000, 1000)); break;
    default: break;
    }
}

static int attr_number(const struct node *n, const char *name, int missing)
{
    const char *v = node_attr(n, name);
    return v && isdigit((unsigned char)*v) ? atoi(v) : missing;
}

static struct length attr_length(const char *v)
{
    struct length l;
    int n = 0;
    l.v = v ? within(atoi(v), LENGTH_MAX) : 0;
    while (v && isdigit((unsigned char)v[n])) n++;
    l.percent = v && v[n] == '%';
    l.is_auto = !n || l.v <= 0;
    if (l.percent) l.v *= 100;
    return l;
}

/* Attributes from before CSS */
static void old_attributes(const struct node *n, struct style *st)
{
    const char *v;
    color c;
    int i, k;
    if ((v = node_attr(n, "bgcolor")) && css_color(v, (int)strlen(v), &c) == 1) st->bg = c, st->has_bg = 1;
    if ((n->tag == TAG_font && (v = node_attr(n, "color"))) || (n->tag == TAG_body && (v = node_attr(n, "text"))))
        if (css_color(v, (int)strlen(v), &c) == 1) st->fg = c;
    if (n->tag == TAG_font && (v = node_attr(n, "size"))) {
        static const unsigned char px[8] = { 10, 10, 14, 16, 20, 24, 32, 32 };
        k = within(atoi(v), 7);
        if (*v == '+' || *v == '-') k += 3;
        st->size = px[k < 1 ? 1 : k > 7 ? 7 : k];
    }
    if ((v = node_attr(n, "align"))) {
        if (n->tag == TAG_table) {
            if (!strcmp(v, "center")) st->margin[1].is_auto = st->margin[3].is_auto = 1;
        } else if (n->tag != TAG_img) {
            st->align = tolower((unsigned char)*v) == 'c' ? ALIGN_CENTER : tolower((unsigned char)*v) == 'r' ? ALIGN_RIGHT : ALIGN_LEFT;
        }
    }
    if ((n->tag == TAG_td || n->tag == TAG_th || n->tag == TAG_tr) && (v = node_attr(n, "valign")))
        st->valign = *v == 't' ? V_TOP : *v == 'b' ? V_BOTTOM : V_MIDDLE;
    if (n->tag == TAG_table || n->tag == TAG_td || n->tag == TAG_th || n->tag == TAG_img || n->tag == TAG_hr) {
        st->width = attr_length(node_attr(n, "width"));
        if (n->tag == TAG_img || n->tag == TAG_td || n->tag == TAG_th) st->height = attr_length(node_attr(n, "height"));
    }
    if (n->tag == TAG_table) {
        v = node_attr(n, "border");
        k = v ? attr_number(n, "border", 1) : 0;
        for (i = 0; i < 4; i++) st->border[i] = (unsigned char)(k > 10 ? 10 : k), st->border_color[i] = 0x9aa0a6;
        st->cell_padding = (short)within(attr_number(n, "cellpadding", 1), 1000);
        st->cell_spacing = (short)within(attr_number(n, "cellspacing", 2), 1000);
    }
    if (n->tag == TAG_td || n->tag == TAG_th) {
        const struct node *t = n->parent;
        for (i = 0; i < 4; i++) st->padding[i].v = st->cell_padding;
        while (t && t->tag != TAG_table) t = t->parent;
        if (t && node_attr(t, "border") && attr_number(t, "border", 1) > 0)
            for (i = 0; i < 4; i++) st->border[i] = 1, st->border_color[i] = 0x9aa0a6;
        if (node_attr(n, "nowrap")) st->space = WS_NOWRAP;
    }
    if (n->tag == TAG_ol && (v = node_attr(n, "type")))
        st->list = *v == 'a' ? LIST_ALPHA : *v == 'A' ? LIST_UPPER_ALPHA : *v == 'i' ? LIST_ROMAN : *v == 'I' ? LIST_UPPER_ROMAN : LIST_DECIMAL;
}

static void compute(struct sheet *s, struct document *doc, struct node *n, const struct style *up)
{
    const struct rule *found[MAX_MATCH];
    int count = 0, i, pass;
    struct style *st = n->style ? n->style : arena_get(&doc->mem, sizeof *st);     /* again: after another style sheet */
    const char *v;
    struct decl *own = NULL;
    const struct decl *d;
    struct node *c;

    *st = *up;
    st->display = D_INLINE;
    st->valign = V_BASELINE;
    st->has_bg = st->floating = 0;
    memset(st->margin, 0, sizeof st->margin);
    memset(st->padding, 0, sizeof st->padding);
    memset(st->border, 0, sizeof st->border);
    memset(&st->max_width, 0, sizeof st->max_width);
    memset(&st->width, 0, sizeof st->width);
    memset(&st->height, 0, sizeof st->height);
    st->width.is_auto = st->max_width.is_auto = st->height.is_auto = 1;
    if (n->tag == TAG_table) st->bold = st->italic = 0;
    if (n->tag == TAG_a && node_attr(n, "name") && !node_attr(n, "href")) st->underline = up->underline;

    count = collect(n, s->any, found, count);
    count = collect(n, s->by_tag[n->tag], found, count);
    if ((v = node_attr(n, "id")) != NULL) count = collect(n, s->by_key[hash(v)], found, count);
    if ((v = node_attr(n, "class")) != NULL) {
        unsigned long long seen = 0;
        while (*v) {
            char name[64];
            int k = 0;
            while (isspace((unsigned char)*v)) v++;
            for (; *v && !isspace((unsigned char)*v); v++)
                if (k < 63) name[k++] = *v;
            name[k] = 0;
            if (!k || seen >> hash(name) & 1) continue;
            seen |= 1ull << hash(name);
            if (!node_attr(n, "id") || hash(node_attr(n, "id")) != hash(name)) count = collect(n, s->by_key[hash(name)], found, count);
        }
    }
    if ((v = node_attr(n, "style")) != NULL) {
        struct in p = input(s, v, (int)strlen(v));
        own = declarations(s, &p);
    }
    for (pass = 0; pass < 4; pass++) {          /* font size first: em depends on it; then colour of borders */
        int want = pass & 1;                    /* the important ones win */
        if (pass == 2) {
            for (i = 0; i < 4; i++) st->border_color[i] = st->fg;
        }
        for (i = 0; i <= count; i++) {
            /* the page's rules come after the attributes, those of the defaults before */
            if (pass == 2 && (i == count ? (count == 0 || found[count - 1]->weight < 1000000)
                                         : found[i]->weight >= 1000000 && (i == 0 || found[i - 1]->weight < 1000000)))
                old_attributes(n, st);
            for (d = i < count ? found[i]->decls : own; d; d = d->next) {
                if (d->important != want) continue;
                if (pass >= 2) {
                    apply(st, up, d);
                } else if (d->prop == P_SIZE && d->unit != U_AUTO && d->unit != U_INHERIT && d->unit != U_COLOR) {
                    int px = d->unit == U_PERCENT ? d->v / 100 * up->size / 1000 : to_length(d, up->size).v;
                    st->size = px < 8 ? 8 : px > 200 ? 200 : px;
                } else if (d->prop == P_COLOR) {
                    apply(st, up, d);
                }
            }
        }
    }
    if (st->floating && st->display == D_INLINE) st->display = D_INLINE_BLOCK;
    n->style = st;
    for (c = n->first; c; c = c->next)
        if (c->tag != TAG_NONE) compute(s, doc, c, st);
}

void css_apply(struct sheet *s, struct document *d)
{
    struct style root;
    memset(&root, 0, sizeof root);
    root.fg = 0x1c1f22;
    root.size = 16;
    root.cell_spacing = 2;
    root.cell_padding = 1;
    compute(s, d, d->html, &root);
}
