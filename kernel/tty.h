/* Terminals: the line discipline (tty.c) and what it runs on (console.c, pty.c). */
#ifndef K_TTY_H
#define K_TTY_H

#include "vfs.h"

#define TTY_RING 4096u          /* power of two */
#define TTY_LINE 1024u

struct tty {
    u16 ring[TTY_RING];         /* readable: bytes and TTY_EOF marks */
    u32 r_head, r_tail;         /* free running; tail - head = entries */
    char line[TTY_LINE];        /* being edited, not yet readable */
    u32 line_len;
    u32 mode;                   /* N2D_TTY_* */
    u32 size[2];                /* columns, rows */
    int hup;                    /* nobody is at the other end: end of file */
    void (*out)(struct tty *t, const char *s, u32 n);   /* echo; must not sleep */
};

void tty_input(struct tty *t, char c);          /* a character was typed */
int tty_room(struct tty *t, char c);            /* would tty_input keep it? */
int tty_read(struct file *f, u32 ubuf, u32 n);  /* f->priv = the tty */
int tty_ioctl(struct file *f, u32 cmd, u32 arg);
u32 tty_pollin(struct tty *t);                  /* N2D_POLLIN or 0 */
void tty_hangup(struct tty *t);                 /* end of file, SIGHUP, and no longer anybody's terminal */

int pty_reopen(struct file *f, struct tty *t);  /* make f one more descriptor of a pty's terminal side */

#endif
