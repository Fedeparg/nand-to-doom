#ifndef URL_H
#define URL_H

#define URL_MAX 2048

struct url {
    char scheme[12], host[128], path[URL_MAX];      /* path: with the query, without the fragment */
    char fragment[128];
    int port;                                       /* 0: the usual one */
};

int url_parse(const char *s, struct url *u);        /* absolute ones only; 0, or -1 */
void url_print(const struct url *u, char out[URL_MAX]);
/* What a link in the document at base means. 0, or -1 if it makes no sense. */
int url_resolve(const char *base, const char *link, char out[URL_MAX]);
/* What somebody types: adds http://, or file:// for paths */
void url_guess(const char *typed, char out[URL_MAX]);

#endif
