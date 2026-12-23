/* The window server. main.c: programs, input, commands. comp.c: windows on the
 * screen. panel.c: panel, menu, wallpaper, settings. dev.c: the hardware. */
#ifndef WM_H
#define WM_H

#include "../lib/gfx.h"
#include "../lib/keymap.h"
#include "../lib/wmproto.h"

#define TITLE_H 24
#define PANEL_H 30
#define GRIP 5                  /* the edge of a window can be caught this far outside */
#define MAX_WINDOWS 48
#define MAX_CLIENTS 32

struct client {
    struct conn c;
};

struct win {
    struct client *cl;
    int id;                     /* the program's number for it */
    struct rect r;              /* contents, on the screen */
    color *buf;
    size_t buf_len;
    int bw, bh;                 /* size of buf: differs from r while the program catches up */
    int flags, min_w, min_h;
    int hidden, maximized;
    struct rect before;         /* being maximized */
    char title[96];
    int serial;                 /* order of creation, for the panel */
};

/* dev.c */
int dev_open(int w, int h);             /* 0, or -1 with a message printed */
void dev_retake(void);                  /* after another program used the devices */
void dev_close(void);
void dev_present(void);
int dev_input_fd(void);
int dev_read_input(unsigned *ev, int max);      /* number of events, 0 if none */
extern struct surf screen;

/* comp.c */
extern struct win *stack[MAX_WINDOWS];  /* bottom to top */
extern int nstack;
extern int pointer_x, pointer_y;
struct stats { unsigned frames, pixels, last_us, max_us; unsigned long long total_us; };
extern struct stats stats;
void damage(struct rect r);
int damaged(void);
void compose(void);                     /* repaint what is damaged and present it */
struct rect outer(const struct win *w); /* with its frame */
struct rect work_area(void);            /* the screen without the panel */
void pointer_move(int x, int y);        /* no clipping done here */
void win_raise(struct win *w);
void win_place(struct win *w, struct rect r);   /* move and resize on the screen */
void win_damage_title(struct win *w);
enum hit { HIT_NONE, HIT_CONTENT, HIT_TITLE, HIT_CLOSE, HIT_MAX, HIT_MIN, HIT_PANEL, HIT_MENU,
           HIT_EDGE = 16 /* + 1 left, 2 right, 4 top, 8 bottom */ };
struct win *hit_test(int x, int y, int *what);

/* panel.c */
extern struct surf wallpaper;
struct settings {
    int width, height, layout, zone;    /* zone: minutes east of UTC */
};
extern struct settings settings;
void settings_read(const char *file);
void wallpaper_make(int w, int h);
struct rect panel_rect(void);
struct rect menu_rect(void);            /* empty when closed */
void panel_draw(struct surf *s);        /* respects the clip of s */
void menu_draw(struct surf *s);
void menu_open(int open);
int menu_is_open(void);
void menu_hover(int x, int y);
void menu_click(int x, int y);
int menu_key(int usage);                /* 1 if used */
void panel_click(int x, int y);
int panel_tick(void);                   /* redraws the clock when it changes; ms until the next change */
void panel_changed(void);               /* windows or layout did */
void autostart(void);
int panel_describe(char *out, int size);

/* main.c */
extern struct win *focused;
extern struct keymap keymap;
void focus_win(struct win *w);          /* NULL: nobody */
void focus_top(void);
void win_hide(struct win *w, int hidden);
void win_maximize(struct win *w);
void win_ask_close(struct win *w);
void win_ask_size(struct win *w, int width, int height);
void spawn(const char *command);
unsigned long long now_us(void);

#endif
