/* Where everything on a page goes: blocks, lines of text, lists, tables, pictures, form fields. */
#ifndef LAYOUT_H
#define LAYOUT_H

#include "css.h"
#include "image.h"

/* node->extra of an <img>, set by the browser */
struct picture { struct picture *next; char *url; int state; struct image im; };
enum { PIC_WANTED, PIC_LOADING, PIC_READY, PIC_FAILED };

/* node->extra of <input>, <button> and <textarea>, made by layout_controls */
struct control { int kind; struct text value; int checked; struct node *form; };
enum { CTL_TEXT, CTL_PASSWORD, CTL_CHECK, CTL_RADIO, CTL_BUTTON, CTL_HIDDEN };

enum { I_TEXT, I_RECT, I_IMAGE, I_CONTROL };
struct item {
    unsigned char kind, underline, strike, sides;       /* sides: bit mask of borders drawn by an I_RECT */
    int x, y, w, h;
    color c;                                            /* text, or filling */
    const struct font *font;
    const char *text;
    int len;
    struct node *node, *link;                           /* link: the <a href> around it, or NULL */
};

struct layout {
    struct arena mem;
    struct item *item;
    int n, cap;
    int w, h;                                           /* of the page; w may exceed what was asked for */
    color bg;
    struct place { const struct node *node; int y; } *place;        /* of nodes with an id or a name */
    int nplaces, places_cap;
};

struct layout *layout_page(struct document *d, int width);      /* after css_apply */
void layout_free(struct layout *l);
/* The page's (0, 0) goes to (x, y) of s */
void layout_draw(const struct layout *l, struct surf *s, int x, int y, const struct node *focus);
const struct item *layout_at(const struct layout *l, int x, int y);     /* a link or control there, or NULL */
int layout_find(const struct layout *l, const char *id);        /* y of that place, or -1 */
void layout_dump(const struct layout *l, struct text *out);     /* for tests */

void layout_controls(struct document *d);
void layout_controls_free(struct document *d);

#endif
