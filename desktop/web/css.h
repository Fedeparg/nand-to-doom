/* Style sheets: a subset of CSS 2.1. Selectors: element, #id, .class, [attribute], :first-child,
 * :last-child, :link, descendants and children. Properties: see the table in css.c. */
#ifndef CSS_H
#define CSS_H

#include "../lib/gfx.h"
#include "html.h"

enum { D_NONE, D_INLINE, D_BLOCK, D_INLINE_BLOCK, D_LIST_ITEM, D_TABLE, D_ROW_GROUP, D_ROW, D_CELL, D_CAPTION };
enum { WS_NORMAL, WS_PRE, WS_NOWRAP, WS_PRE_WRAP };
enum { ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT };
enum { LIST_NONE, LIST_DISC, LIST_CIRCLE, LIST_SQUARE, LIST_DECIMAL, LIST_ALPHA, LIST_UPPER_ALPHA, LIST_ROMAN, LIST_UPPER_ROMAN };
enum { V_BASELINE, V_SUB, V_SUPER, V_TOP, V_MIDDLE, V_BOTTOM };

struct length { short percent, is_auto; int v; };       /* pixels, or hundredths of a per cent */

struct style {
    /* inherited */
    color fg;
    int size;                           /* of the font, pixels */
    unsigned char bold, italic, mono, underline, strike, align, space, list, hidden;
    short line_height;                  /* hundredths of the font size; 0: normal; < 0: pixels */
    short cell_padding, cell_spacing;   /* of the table around it */
    /* not inherited */
    unsigned char display, valign, has_bg, floating;
    color bg;
    struct length margin[4], padding[4];        /* top, right, bottom, left */
    unsigned char border[4];
    color border_color[4];
    struct length width, max_width, height;
};

#define LENGTH_MAX 100000               /* pixels; longer ones, also as a percentage of something, are cut */

struct sheet;

struct sheet *css_new(int view_width);              /* with the rules for what HTML means */
void css_add(struct sheet *s, const char *text, int len);
void css_free(struct sheet *s);
void css_apply(struct sheet *s, struct document *d);    /* sets style of every element */

int css_color(const char *s, int len, color *out);      /* 1 if it is one; 2: transparent */
int length_px(struct length l, int whole);              /* 0 for auto */

#endif
