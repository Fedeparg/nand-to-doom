/* A document being edited: text, cursor, selection, undo, colours. The window (apps/editor.c) and
 * the terminal (apps/edit.c) only show it and pass keys on. */
#ifndef DOC_H
#define DOC_H

#include "buf.h"
#include "text.h"

enum { LANG_NONE, LANG_C, LANG_SCRIPT };
enum { T_PLAIN, T_KEYWORD, T_TYPE, T_STRING, T_NUMBER, T_COMMENT, T_DIRECTIVE, T_COUNT };

struct doc_cell { unsigned short ch; unsigned char kind, selected; };

struct doc {
    struct buf *b;
    int at, mark;                       /* cursor, other end of the selection */
    char path[256];                     /* "" without a name */
    int lang;
    struct { int exists; unsigned long ino, size; long long when; } disk;       /* the file as we know it */

    /* private */
    int goal;                           /* column that up and down try to keep; -1: that of the cursor */
    struct undo { int at, n, inserted, group; char *s; int cap; } *undo;
    int nundo, undo_cap, done;          /* ops 0 .. done - 1 are in effect */
    int group, saved, typing;           /* saved: value of done when written; -1: cannot come back */
    unsigned char *state;               /* of the colours at the start of each line */
    int state_cap, valid, known;        /* states up to valid are right; see lines_changed */
    char *line;                         /* scratch */
    unsigned char *kinds;
    int line_cap;
};

struct doc *doc_new(void);
void doc_free(struct doc *d);
/* Replaces everything with the file. 0, or -1 and errno (then d is as before). A missing file gives
 * an empty document with that name, and 1. */
int doc_load(struct doc *d, const char *path);
int doc_save(struct doc *d);            /* 0, or -1 and errno */
int doc_set_path(struct doc *d, const char *path);      /* 0, or -1 and errno if it is too long */
int doc_replaced(const struct doc *d);  /* is there a file with this name that is not what we loaded or saved? */
int doc_modified(const struct doc *d);
/* For a program that has to end now: changes that are not saved go to the file's name + ".rescue~". */
void doc_rescue(const struct doc *d);
int doc_rescued(const struct doc *d);   /* is there such a file? */

/* Handles moving, selecting, typing, deleting, and ctrl + a, z, y. page: lines in the window.
 * Returns 0 if the key is not for it. */
int doc_key(struct doc *d, int usage, unsigned ch, int mods, int page);
void doc_move(struct doc *d, int at, int keep_mark);
void doc_insert(struct doc *d, const char *s, int n);       /* replaces the selection */
void doc_selection(const struct doc *d, int *from, int *to);
void doc_get(const struct doc *d, int from, int to, struct text *out);
void doc_undo(struct doc *d);
void doc_redo(struct doc *d);
int doc_find(struct doc *d, const char *needle, int back);  /* selects the next one, around the end; 0 if none */

/* Screen columns: tabs go to multiples of 8 */
void doc_where(struct doc *d, int at, int *line, int *column);
int doc_place(struct doc *d, int line, int column);         /* the offset nearest to it */
/* Cells of a line from column first on; returns how many it has (0..n) */
int doc_cells(struct doc *d, int line, int first, struct doc_cell *out, int n);

#endif
