#ifndef TEXT_H
#define TEXT_H

/* A growing string */
struct text { char *s; int len, cap; };
void text_add(struct text *t, const char *s, int len);      /* len < 0: to the end */
void text_printf(struct text *t, const char *fmt, ...);     /* up to 1000 characters */
void text_free(struct text *t);

#endif
