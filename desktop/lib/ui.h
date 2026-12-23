/* The toolkit: windows with widgets in them, and the event loop of a program.
 *
 *   int main(int argc, char **argv)
 *   {
 *       struct window *w = ui_window("Hello", 300, 200, 0);
 *       ui_button(w, "Quit", quit, NULL)->w.r = rect_make(10, 10, 80, 26);
 *       return ui_run();
 *   }
 *
 * Nothing is drawn while events are handled: changes mark widgets dirty, and the
 * loop paints them once there is nothing more to handle. */
#ifndef UI_H
#define UI_H

#include "gfx.h"
#include "keymap.h"
#include "wmproto.h"

/* Theme */
#define UI_BG RGB(0xf0, 0xf0, 0xee)
#define UI_FG RGB(0x22, 0x26, 0x2a)
#define UI_DIM RGB(0x70, 0x78, 0x80)
#define UI_LINE RGB(0xc2, 0xc6, 0xca)
#define UI_PAPER RGB(0xff, 0xff, 0xff)
#define UI_SELECT RGB(0xbd, 0xd7, 0xf1)
#define UI_ACCENT RGB(0xd9, 0x6a, 0x29)

struct window;
struct widget;

struct key { int usage; unsigned ch; int mods, down; };  /* down: 1, 2 repeated; releases are not delivered */
struct mouse {
    int x, y;                   /* in the widget */
    int kind;                   /* M_*; M_MOVE while a button is held also from outside */
    int button, wheel, mods;
    int clicks;                 /* M_DOWN: 2 for the second of a double click */
    int held;                   /* bit mask of buttons down */
};

/* A growing string */
struct text { char *s; int len, cap; };
void text_add(struct text *t, const char *s, int len);      /* len < 0: to the end */
void text_printf(struct text *t, const char *fmt, ...);     /* up to 1000 characters */
void text_free(struct text *t);

/* A widget begins with this. All functions are optional. */
struct widget {
    struct window *win;
    struct widget *next;                /* later ones lie above */
    struct rect r;                      /* in the window */
    int hidden, dirty, focusable;
    void (*draw)(struct widget *w, struct surf *s);         /* s is clipped to r; must cover all of r ... */
    struct rect drawn;                  /* ... or set this to the part it painted (window coordinates) */
    int (*key)(struct widget *w, const struct key *k);      /* returns 1 if it was for it */
    void (*mouse)(struct widget *w, const struct mouse *m);
    void (*focus)(struct widget *w, int on);
    void (*paste)(struct widget *w, const char *s, int len);
    void (*describe)(struct widget *w, struct text *out);   /* one or more lines "  kind ..." */
    void *data;
};

struct window {
    int id, w, h, flags;
    struct surf s;
    size_t map_len;
    color bg;
    struct widget *widgets, *focus, *grab;
    int focused, held;
    struct rect exposed;                /* to be filled with bg */
    char title[96];
    void (*layout)(struct window *w);                       /* after every change of size: place the widgets */
    int (*key)(struct window *w, const struct key *k);      /* before the widgets; 1 = used */
    void (*close)(struct window *w);                        /* default: ui_quit(0) */
    void *data;
    struct menubar *menubar;            /* one of each at most */
    struct popup *popup;
    struct prompt *prompt;
    struct window *next;
};

struct window *ui_window(const char *title, int w, int h, int flags);   /* exits with a message without a server */
void ui_window_free(struct window *w);
void ui_title(struct window *w, const char *title);
void ui_min_size(int w, int h);                             /* of the windows made from now on */
void widget_add(struct window *win, struct widget *w);
void widget_remove(struct widget *w);
void widget_dirty(struct widget *w);
void widget_show(struct widget *w, int on);
void widget_focus(struct widget *w);
void ui_expose(struct window *win, struct rect r);          /* repaint what lies there */
void ui_layout(struct window *win);                         /* place everything again */

int ui_run(void);                                           /* until ui_quit; returns its argument */
void ui_quit(int status);
/* fn runs in the loop when fd is ready (POLLIN, POLLOUT); events = 0 stops watching */
void ui_watch(int fd, int events, void (*fn)(int fd, int revents, void *data), void *data);
/* fn runs once after ms; starting the same fn and data again moves it; ms < 0 cancels it */
void ui_timer(int ms, void (*fn)(void *data), void *data);
unsigned ui_ms(void);

void ui_copy(const char *s, int len);
void ui_paste(struct widget *w);                            /* w->paste is called later */
void ui_spawn(const char *program, const char *arg);        /* arg may be NULL */

/* ---- widgets.c ---- */

struct label { struct widget w; char *text; const struct font *font; color fg; int right; };
struct label *ui_label(struct window *win, const char *text);
void label_set(struct label *l, const char *text);

struct button { struct widget w; char *text; void (*click)(void *data); void *arg; int down, disabled; };
struct button *ui_button(struct window *win, const char *text, void (*click)(void *data), void *arg);
void button_enable(struct button *b, int on);

struct field {
    struct widget w;
    char *s;                            /* UTF-8 */
    int len, cap, at, mark;             /* cursor, other end of the selection */
    int scroll;                         /* pixels */
    void (*enter)(struct field *f);
    int (*special)(struct field *f, const struct key *k);   /* keys it does not use itself */
};
struct field *ui_field(struct window *win, void (*enter)(struct field *f));
void field_set(struct field *f, const char *s);             /* and selects it all */

#define SCROLLBAR_W 14
struct scrollbar {
    struct widget w;
    int total, page, pos;
    void (*moved)(struct scrollbar *b);
    int grab;
};
struct scrollbar *ui_scrollbar(struct window *win, void (*moved)(struct scrollbar *b));
void scrollbar_set(struct scrollbar *b, int total, int page, int pos);  /* clamps pos; does not call moved */

struct list {
    struct widget w;
    int count, selected, top;
    void *ctx;
    /* text of row i, column c; empty after the last column */
    const char *(*cell)(struct list *l, int i, int c);
    int columns[6];                     /* x of each; a negative one is right-aligned there */
    void (*chosen)(struct list *l, int i);      /* double click or Enter */
    void (*moved)(struct list *l);              /* the selection */
    struct scrollbar *bar;
};
struct list *ui_list(struct window *win);
void list_place(struct list *l, struct rect r);
void list_update(struct list *l, int count);
void list_select(struct list *l, int i);

/* "File|New=ctrl+N|Open...=ctrl+O|-|Quit": title, then items; item numbers count from 1 across the
 * separators. fn gets menu * 100 + item. */
struct menubar { struct widget w; const char *const *menus; int count, open; void (*fn)(int id, void *arg); void *arg; };
#define MENUBAR_H 24
struct menubar *ui_menubar(struct window *win, const char *const *menus, int count, void (*fn)(int id, void *arg), void *arg);
/* A menu anywhere: items as above without the title; fn gets the item. */
void ui_popup(struct window *win, int x, int y, const char *items, void (*fn)(int item, void *arg), void *arg);
void ui_popup_close(struct window *win);

/* A line at the bottom of the window that asks for a text... */
#define PROMPT_H 34
void ui_prompt(struct window *win, const char *question, const char *preset, void (*fn)(struct window *win, const char *answer));
/* ... or for one of a few buttons ("Save|Discard|Cancel": 0, 1, 2); Esc is the last. fn may be NULL. */
void ui_ask(struct window *win, const char *question, const char *buttons, void (*fn)(struct window *win, int answer));

#endif
