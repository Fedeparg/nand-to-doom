/* Gets a document: http, file or about. Never waits: the caller watches the descriptor. */
#ifndef FETCH_H
#define FETCH_H

#include "url.h"

struct fetch {
    char url[URL_MAX];                  /* where it came from in the end, after redirections */
    int fd;                             /* watch it for events (POLLIN, POLLOUT), then call fetch_step */
    int events;
    int done;                           /* 1: finished. error or body is set */
    char error[160];                    /* "" if there is a body, even that of an error page */
    int status;                         /* of HTTP; 200 for files */
    char type[64], charset[24];         /* media type in lower case */
    char *body;                         /* a NUL follows */
    int len;

    int phase, redirects, scanned;      /* private */
    char *in;
    int n, cap;
};

struct fetch *fetch_start(const char *url);     /* NULL without memory; may be done at once */
void fetch_step(struct fetch *f);               /* fd or events may change; stop watching the old fd first */
void fetch_fail(struct fetch *f, const char *why);
void fetch_free(struct fetch *f);

#endif
