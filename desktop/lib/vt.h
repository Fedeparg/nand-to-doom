/* A terminal's screen: a program's output goes in, a grid of characters comes
 * out. Pure: no window, no process. The control sequences are those of ECMA-48
 * that programs written for a VT100 use, with colours. */
#ifndef VT_H
#define VT_H

#include "text.h"

enum { VT_BOLD = 1, VT_UNDERLINE = 2, VT_REVERSE = 4, VT_DIM = 8, VT_FG = 16, VT_BG = 32 /* fg, bg are set */ };

struct vt_cell {
    unsigned short ch;              /* 0: never written, like a space */
    unsigned short attr;
    unsigned char fg, bg;           /* 0..255: 16 colours, a 6x6x6 cube, greys */
};

struct vt_line { struct vt_cell *cell; int n; int wrapped; };   /* cells after n are blank; wrapped: goes on below */

struct vt {
    int cols, rows;
    int cx, cy;                     /* cursor; cx == cols: about to wrap */
    int cursor_hidden, app_keys, paste_marks, alternate;
    int bell, title_changed;        /* the owner clears them */
    char title[80];
    char *dirty;                    /* by row; the owner clears them */
    int moved;                      /* lines that have scrolled into the history; the owner clears it */
    /* Lines are numbered from the first ever; those from top - kept to top - 1 are history */
    long top;
    int kept;
    struct text reply;              /* what the terminal answers to the program; the owner sends and empties it */

    /* private */
    struct vt_line *line, *other;   /* the screen, and the one that is not shown */
    struct vt_line *hist;           /* ring */
    int hist_max, hist_at;
    struct vt_cell pen;
    struct { int cx, cy; struct vt_cell pen; int graphics; } saved, main_saved;
    int region_top, region_bottom;  /* rows of the scroll region, both included */
    int insert, no_wrap, origin, graphics, graphics_g1, shifted;
    unsigned char *tabs;
    int state;
    int param[16], nparam, private_mark, inter;
    char osc[96];
    int nosc;
    unsigned char utf[4];
    int nutf, needed;
};

struct vt *vt_new(int cols, int rows, int history);     /* NULL without memory */
void vt_free(struct vt *t);
void vt_write(struct vt *t, const char *s, int len);
void vt_resize(struct vt *t, int cols, int rows);
const struct vt_line *vt_line(const struct vt *t, long n);      /* NULL if gone */
/* Text from (line, column) to (line, column), the end not included */
void vt_text(const struct vt *t, long l0, int c0, long l1, int c1, struct text *out);
/* What a key sends; returns the length (0: nothing) */
int vt_key(const struct vt *t, int usage, unsigned ch, int mods, char out[16]);
void vt_clear_history(struct vt *t);

#endif
