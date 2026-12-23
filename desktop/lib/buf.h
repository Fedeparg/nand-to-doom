/* The text of an editor: bytes in chunks of a few KiB, each with its count of newlines, so that
 * neither an edit nor finding a line touches more than one chunk and the table of chunks. */
#ifndef BUF_H
#define BUF_H

struct buf;

struct buf *buf_new(void);                              /* the program ends if there is no memory */
void buf_free(struct buf *b);
int buf_len(const struct buf *b);
int buf_lines(const struct buf *b);                     /* newlines + 1 */
int buf_insert(struct buf *b, int at, const char *s, int n);    /* 0, or -1 without memory: then nothing changed */
void buf_delete(struct buf *b, int at, int n);
int buf_read(const struct buf *b, int at, char *out, int n);    /* returns how many bytes there were */
int buf_byte(const struct buf *b, int at);              /* -1 outside */
int buf_line_start(const struct buf *b, int line);      /* lines count from 0; the length for lines after the last */
int buf_line_end(const struct buf *b, int line);        /* where its newline is, or the end */
int buf_line_of(const struct buf *b, int at);
/* Next occurrence that begins at from or later (back: strictly before from), or -1. Letters of ASCII
 * match in both cases unless the needle has a capital. */
int buf_find(const struct buf *b, int from, const char *needle, int n, int back);

#endif
