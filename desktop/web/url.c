/* RFC 3986, the parts that web pages use. */
#include "url.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Length of "scheme:" at the start, or 0 */
static int scheme_len(const char *s)
{
    int n = 0;
    if (!isalpha((unsigned char)s[0])) return 0;
    while (isalnum((unsigned char)s[n]) || s[n] == '+' || s[n] == '-' || s[n] == '.') n++;
    return s[n] == ':' ? n + 1 : 0;
}

static void copy(char *d, int size, const char *s, int n)
{
    if (n > size - 1) n = size - 1;
    memcpy(d, s, (size_t)n);
    d[n] = 0;
}

/* Copies a path; blanks and controls become %XX. */
static void copy_path(char *d, int size, const char *s, int n)
{
    int i, k = 0;
    for (i = 0; i < n && k < size - 4; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c <= ' ' || c == '"' || c == '<' || c == '>') k += sprintf(d + k, "%%%02X", c);
        else d[k++] = (char)c;
    }
    d[k] = 0;
}

int url_parse(const char *s, struct url *u)
{
    int n = scheme_len(s), i;
    const char *p = s + n;

    memset(u, 0, sizeof *u);
    if (n < 2 || n > (int)sizeof u->scheme) return -1;
    for (i = 0; i < n - 1; i++) u->scheme[i] = (char)tolower((unsigned char)s[i]);
    if (p[0] == '/' && p[1] == '/') {
        int host = (int)strcspn(p += 2, "/?#");
        const char *at = memchr(p, '@', (size_t)host), *colon;
        const char *end = p + host;
        if (at) p = at + 1;
        colon = memchr(p, ':', (size_t)(end - p));
        if (colon) u->port = atoi(colon + 1);
        if (u->port < 0 || u->port > 65535) return -1;
        host = (int)((colon ? colon : end) - p);
        if (host >= (int)sizeof u->host) return -1;
        for (i = 0; i < host; i++) {    /* the name goes into the request as it is */
            if ((unsigned char)p[i] <= ' ' || p[i] == 0x7f) return -1;
            u->host[i] = (char)tolower((unsigned char)p[i]);
        }
        p = end;
    }
    n = (int)strcspn(p, "#");
    if (p[n]) copy(u->fragment, (int)sizeof u->fragment, p + n + 1, (int)strlen(p + n + 1));
    if (*p == '?' || !n) {              /* no path: the root */
        if (strcmp(u->scheme, "about")) u->path[0] = '/';
        copy_path(u->path + strlen(u->path), (int)sizeof u->path - 1, p, n);
    } else {
        copy_path(u->path, (int)sizeof u->path, p, n);
    }
    if (!strcmp(u->scheme, "http") && (!*u->host || u->path[0] != '/')) return -1;
    return 0;
}

void url_print(const struct url *u, char out[URL_MAX])
{
    static char all[sizeof *u + 32];
    char port[12] = "";
    if (u->port) sprintf(port, ":%d", u->port);
    sprintf(all, "%s:%s%s%s%s%s%s", u->scheme, *u->host || !strcmp(u->scheme, "file") ? "//" : "", u->host, port, u->path,
            *u->fragment ? "#" : "", u->fragment);
    copy(out, URL_MAX, all, (int)strlen(all));
}

/* Takes "." and ".." out of a path that begins with '/'. */
static void tidy(char *path)
{
    char *query = path + strcspn(path, "?"), *in = path, *out = path;
    char *rest = malloc(strlen(query) + 1);
    if (!rest) return;
    strcpy(rest, query);
    *query = 0;
    while (*in) {
        int n = (int)strcspn(in + 1, "/") + 1;      /* "/name" */
        if (n == 2 && in[1] == '.') {
            if (!in[n]) *out++ = '/';
        } else if (n == 3 && in[1] == '.' && in[2] == '.') {
            while (out > path && *--out != '/') {}
            if (!in[n]) *out++ = '/';
        } else {
            memmove(out, in, (size_t)n);
            out += n;
        }
        in += n;
    }
    if (out == path) *out++ = '/';
    strcpy(out, rest);
    free(rest);
}

int url_resolve(const char *base, const char *link, char out[URL_MAX])
{
    struct url b, u;
    static char text[2 * URL_MAX];
    int n;

    while (isspace((unsigned char)*link)) link++;
    n = (int)strlen(link);
    while (n && isspace((unsigned char)link[n - 1])) n--;
    if (n >= URL_MAX) return -1;
    if (scheme_len(link)) {
        copy(text, (int)sizeof text, link, n);
        if (url_parse(text, &u) < 0) return -1;
    } else {
        if (url_parse(base, &b) < 0) return -1;
        u = b;
        *u.fragment = 0;
        if (n >= 2 && link[0] == '/' && link[1] == '/') {
            snprintf(text, sizeof text, "%s:%.*s", b.scheme, n, link);
            if (url_parse(text, &u) < 0) return -1;
        } else {
            int f = (int)strcspn(link, "#"), keep;
            if (f > n) f = n;
            if (f < n) copy(u.fragment, (int)sizeof u.fragment, link + f + 1, n - f - 1);
            if (f) {
                if (link[0] == '/') keep = 0;
                else {
                    keep = (int)strcspn(b.path, "?");
                    if (link[0] != '?') while (keep && b.path[keep - 1] != '/') keep--;
                }
                if (keep + 3 * f >= URL_MAX) return -1;
                copy_path(u.path + keep, (int)sizeof u.path - keep, link, f);
            }
        }
    }
    if (u.path[0] == '/') tidy(u.path);
    url_print(&u, out);
    return 0;
}

void url_guess(const char *typed, char out[URL_MAX])
{
    int n = scheme_len(typed);
    while (*typed == ' ') typed++;
    if (typed[0] == '/') snprintf(out, URL_MAX, "file://%s", typed);
    else if (n && !isdigit((unsigned char)typed[n])) snprintf(out, URL_MAX, "%s", typed);  /* not host:port */
    else snprintf(out, URL_MAX, "http://%s", typed);
}
