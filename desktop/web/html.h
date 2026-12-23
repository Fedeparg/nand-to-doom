/* From the text of a page to a tree. Tolerant: any input gives a tree with html, head and body. */
#ifndef HTML_H
#define HTML_H

#include "../lib/text.h"
#include "arena.h"

/* The elements that somebody treats specially; the others are T_OTHER, with their name. */
#define HTML_TAGS(X) \
    X(a) X(address) X(article) X(aside) X(b) X(base) X(big) X(blockquote) X(body) X(br) X(button) X(caption) X(center) \
    X(cite) X(code) X(col) X(colgroup) X(dd) X(del) X(details) X(dfn) X(dir) X(div) X(dl) X(dt) X(em) X(fieldset) \
    X(figcaption) X(figure) X(font) X(footer) X(form) X(h1) X(h2) X(h3) X(h4) X(h5) X(h6) X(head) X(header) X(hr) \
    X(html) X(i) X(iframe) X(img) X(input) X(ins) X(kbd) X(label) X(li) X(link) X(main) X(mark) X(menu) X(meta) X(nav) \
    X(noscript) X(ol) X(option) X(p) X(pre) X(q) X(s) X(samp) X(script) X(section) X(select) X(small) X(span) \
    X(strike) X(strong) X(style) X(sub) X(summary) X(sup) X(svg) X(table) X(tbody) X(td) X(template) X(textarea) \
    X(tfoot) X(th) X(thead) X(title) X(tr) X(tt) X(u) X(ul) X(var) X(video)

#define HTML_ENUM(name) TAG_##name,
enum { TAG_NONE, HTML_TAGS(HTML_ENUM) TAG_OTHER };
#undef HTML_ENUM

struct attr { const char *name, *value; struct attr *next; };

struct node {
    int tag;                            /* TAG_NONE: text */
    const char *name;                   /* of the element, in lower case */
    const char *text;                   /* of text, UTF-8 */
    int len;
    struct attr *attrs;
    struct node *parent, *first, *last, *next;
    struct style *style;                /* css.c */
    void *extra;                        /* of the browser: picture, state of a form field */
};

struct document {
    struct arena mem;
    struct node *html, *head, *body;
};

/* charset: from the HTTP header, "" if unknown; the page may name its own */
struct document *html_parse(const char *s, int len, const char *charset);
void html_free(struct document *d);

const char *node_attr(const struct node *n, const char *name);  /* NULL if missing */
void node_text(const struct node *n, struct text *out);         /* all text inside */
struct node *node_find(struct node *root, int tag);             /* the first one, root included, or NULL */
struct node *node_after(const struct node *n, const struct node *root);     /* in order of the document */
void html_dump(const struct node *n, int depth, struct text *out);          /* for tests */

#endif
