/* HTTP/1.1 (RFC 9112), one request per connection. Names are resolved by the kernel, through
 * /dev/net (net/docs/N2NET.md). */
#include "fetch.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define BODY_MAX (8 << 20)              /* the machine has 128 MiB for everything */

enum { RESOLVING, CONNECTING, READING };

static void begin(struct fetch *f);

void fetch_fail(struct fetch *f, const char *why)
{
    if (f->fd >= 0) close(f->fd);
    f->fd = -1;
    if (why != f->error) snprintf(f->error, sizeof f->error, "%s", why);
    f->done = 1;
}

static int room(struct fetch *f, int more)
{
    int cap = f->cap ? f->cap : 8192;
    char *p;
    if (f->n + more + 1 <= f->cap) return 1;
    while (cap < f->n + more + 1) cap *= 2;
    p = cap > BODY_MAX ? NULL : realloc(f->in, (size_t)cap);
    if (!p) {
        fetch_fail(f, "The document is too big.");
        return 0;
    }
    f->in = p;
    f->cap = cap;
    return 1;
}

static void add(struct fetch *f, const char *s)
{
    int n = (int)strlen(s);
    if (f->done || !room(f, n)) return;
    memcpy(f->in + f->n, s, (size_t)n + 1);
    f->n += n;
}

static void finish(struct fetch *f, int from, int len)
{
    if (f->fd >= 0) close(f->fd);
    f->fd = -1;
    if (!f->in && !room(f, 0)) return;
    f->body = f->in + from;
    f->len = len;
    f->body[len] = 0;
    f->done = 1;
}

/* ---- files ---- */

static int unhex(int c) { return isdigit(c) ? c - '0' : (tolower(c) - 'a' + 10); }

static void unescape(char *s)
{
    char *d = s;
    for (; *s; s++) {
        if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            *d++ = (char)(unhex((unsigned char)s[1]) * 16 + unhex((unsigned char)s[2]));
            s += 2;
        } else {
            *d++ = *s;
        }
    }
    *d = 0;
}

static int by_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void add_escaped(struct fetch *f, const char *s)
{
    char b[2] = { 0, 0 };
    for (; *s; s++) {
        b[0] = *s;
        add(f, *s == '<' ? "&lt;" : *s == '&' ? "&amp;" : *s == '"' ? "&quot;" : b);
    }
}

static void list_directory(struct fetch *f, const char *path)
{
    DIR *d = opendir(path);
    struct dirent *e;
    char **names = NULL;
    int n = 0, cap = 0, i;

    if (!d) {
        fetch_fail(f, strerror(errno));
        return;
    }
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".")) continue;
        if (n == cap) {
            char **p = realloc(names, (size_t)(cap = cap * 2 + 32) * sizeof *p);
            if (!p) break;
            names = p;
        }
        names[n] = malloc(strlen(e->d_name) + 1);
        if (names[n]) strcpy(names[n++], e->d_name);
    }
    closedir(d);
    qsort(names, (size_t)n, sizeof *names, by_name);
    add(f, "<title>");
    add_escaped(f, path);
    add(f, "</title><h2>");
    add_escaped(f, path);
    add(f, "</h2><ul>");
    for (i = 0; i < n; i++) {
        struct stat st;
        char full[600];
        const char *slash;
        snprintf(full, sizeof full, "%.300s/%.290s", path, names[i]);
        slash = stat(full, &st) == 0 && S_ISDIR(st.st_mode) ? "/" : "";
        add(f, "<li><a href=\"./");
        add_escaped(f, names[i]);
        add(f, slash);
        add(f, "\">");
        add_escaped(f, names[i]);
        add(f, slash);
        add(f, "</a>");
        free(names[i]);
    }
    free(names);
    strcpy(f->type, "text/html");
    if (!f->done) finish(f, 0, f->n);
}

static void read_file(struct fetch *f, char *path)
{
    static const char *const types[][2] = {
        { ".html", "text/html" }, { ".htm", "text/html" }, { ".css", "text/css" }, { ".png", "image/png" }, { ".bmp", "image/bmp" },
        { ".gif", "image/gif" }
    };
    struct stat st;
    unsigned i;
    int fd;
    size_t len;

    path[strcspn(path, "?")] = 0;
    unescape(path);
    if (stat(path, &st) < 0) {
        snprintf(f->error, sizeof f->error, "%.100s: %s", path, strerror(errno));
        fetch_fail(f, f->error);
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        list_directory(f, path);
        return;
    }
    if (!S_ISREG(st.st_mode)) {         /* a device or a pipe: reading may take for ever, or take something away */
        fetch_fail(f, "This is not a file.");
        return;
    }
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        fetch_fail(f, strerror(errno));
        return;
    }
    while (room(f, 16384)) {
        long n = (long)read(fd, f->in + f->n, 16384);
        if (n <= 0) break;
        f->n += (int)n;
    }
    close(fd);
    strcpy(f->type, "text/plain");
    len = strlen(path);
    for (i = 0; i < sizeof types / sizeof *types; i++)
        if (len > strlen(types[i][0]) && !strcmp(path + len - strlen(types[i][0]), types[i][0])) strcpy(f->type, types[i][1]);
    if (!f->done) finish(f, 0, f->n);
}

/* ---- http ---- */

/* Has this computer got an address? (net/docs/N2NET.md) */
static int network_up(void)
{
    char b[200];
    int fd = open("/dev/net", O_RDWR | O_CLOEXEC);
    long n = fd < 0 ? 0 : (long)read(fd, b, sizeof b - 1);
    if (fd >= 0) close(fd);
    b[n > 0 ? n : 0] = 0;
    return strstr(b, "state up") != NULL;
}

/* f has gone wrong: say so, unless the reason is that there is no network at all. */
static void unreachable(struct fetch *f, const char *why)
{
    struct url u;

    url_parse(f->url, &u);
    if (network_up()) snprintf(f->error, sizeof f->error, "%s", why);
    else snprintf(f->error, sizeof f->error, "This computer has no network, so %.60s cannot be reached. "
                  "It can open its own files: try file:/home/.", u.host);
    fetch_fail(f, f->error);
}

static void connect_to(struct fetch *f, struct in_addr ip, int port)
{
    struct sockaddr_in a;
    f->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (f->fd < 0) {
        fetch_fail(f, strerror(errno));
        return;
    }
    fcntl(f->fd, F_SETFL, O_NONBLOCK);
    fcntl(f->fd, F_SETFD, FD_CLOEXEC);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)(port ? port : 80));
    a.sin_addr = ip;
    if (connect(f->fd, (const struct sockaddr *)&a, sizeof a) < 0 && errno != EINPROGRESS) {
        unreachable(f, strerror(errno));
        return;
    }
    f->phase = CONNECTING;
    f->events = POLLOUT;
}

static void begin(struct fetch *f)
{
    struct url u;
    struct in_addr ip;
    char ask[160];
    int n;

    f->n = f->scanned = 0;
    *f->type = *f->charset = 0;
    f->status = 200;
    if (url_parse(f->url, &u) < 0) {
        fetch_fail(f, "This is not an address that I understand.");
        return;
    }
    if (!strcmp(u.scheme, "file")) {
        read_file(f, u.path);
        return;
    }
    if (strcmp(u.scheme, "http")) {
        snprintf(f->error, sizeof f->error, "This browser does not know \"%s:\" addresses, only http: and file:.", u.scheme);
        fetch_fail(f, f->error);
        return;
    }
    if (inet_aton(u.host, &ip)) {
        connect_to(f, ip, u.port);
        return;
    }
    f->fd = open("/dev/net", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    n = snprintf(ask, sizeof ask, "resolve %s", u.host);
    if (f->fd < 0 || write(f->fd, ask, (size_t)n) != n) {
        unreachable(f, "The network does not answer.");
        return;
    }
    f->phase = RESOLVING;
    f->events = POLLIN;
}

struct fetch *fetch_start(const char *url)
{
    struct fetch *f = calloc(1, sizeof *f);
    if (!f) return NULL;
    snprintf(f->url, sizeof f->url, "%s", url);
    f->fd = -1;
    begin(f);
    return f;
}

void fetch_free(struct fetch *f)
{
    if (!f) return;
    if (f->fd >= 0) close(f->fd);
    free(f->in);
    free(f);
}

/* Value of a header, in the text between the status line and end; NULL if it is not there */
static const char *header(const struct fetch *f, int end, const char *name)
{
    const char *p = f->in, *stop = f->in + end;
    size_t n = strlen(name);
    while ((p = memchr(p, '\n', (size_t)(stop - p))) != NULL && ++p < stop) {
        size_t i;
        for (i = 0; i < n && tolower((unsigned char)p[i]) == name[i]; i++) {}
        if (i == n && p[n] == ':') {
            p += n + 1;
            while (*p == ' ' || *p == '\t') p++;
            return p;
        }
    }
    return NULL;
}

static void copy_token(char *d, int size, const char *s, const char *stop)
{
    int i;
    for (i = 0; i < size - 1 && s[i] && !strchr(stop, s[i]) && s[i] != '\r' && s[i] != '\n'; i++) d[i] = (char)tolower((unsigned char)s[i]);
    d[i] = 0;
}

/* Joins the chunks in place. Returns the length, or -1 if some are missing. */
static int dechunk(char *s, int n, int check_only)
{
    int in = 0, out = 0;
    for (;;) {
        long size = 0;
        int digits = 0;
        while (in < n && isxdigit((unsigned char)s[in]) && size < BODY_MAX) size = size * 16 + unhex((unsigned char)s[in++]), digits++;
        while (in < n && s[in] != '\n') in++;
        if (in >= n || !digits) return digits || in >= n ? -1 : out;    /* nonsense ends it */
        in++;
        if (!size) return out;
        if (size > n - in) return -1;
        if (!check_only) memmove(s + out, s + in, (size_t)size);
        out += (int)size;
        in += (int)size;
        while (in < n && (s[in] == '\r' || s[in] == '\n')) in++;
    }
}

/* Is the answer complete? closed: nothing more will come */
static void look(struct fetch *f, int closed)
{
    const char *h;
    int start = -1, i, len;

    if (f->n) f->in[f->n] = 0;                          /* the end of whatever is looked for below */
    for (i = f->scanned; i + 1 < f->n; i++) {
        if (f->in[i] != '\n') continue;
        if (f->in[i + 1] == '\n') start = i + 2;
        else if (f->in[i + 1] == '\r' && i + 2 < f->n && f->in[i + 2] == '\n') start = i + 3;
        if (start >= 0) break;
    }
    f->scanned = i > 2 ? i - 2 : 0;
    if (start < 0) {
        if (closed) fetch_fail(f, f->n ? "The server's answer makes no sense." : "The server closed the connection without an answer.");
        return;
    }
    if (strncmp(f->in, "HTTP/", 5)) {
        fetch_fail(f, "The server does not speak HTTP.");
        return;
    }
    f->scanned = start - 3 > 0 ? start - 3 : 0;         /* the headers are found again at once next time */
    i = (int)strcspn(f->in, " \n");
    f->status = f->in[i] == ' ' ? atoi(f->in + i) : 0;
    len = f->n - start;
    if ((h = header(f, start, "transfer-encoding")) != NULL && !strncmp(h, "chunked", 7)) {
        int whole = dechunk(f->in + start, len, 1);
        if (whole < 0 && !closed) return;
        if (whole >= 0) len = dechunk(f->in + start, len, 0);
    } else if ((h = header(f, start, "content-length")) != NULL) {
        int want = atoi(h);
        if (len < want && !closed) return;
        if (len > want && want >= 0) len = want;
    } else if (!closed && f->status != 204 && f->status != 304) {
        return;
    }
    if (f->status >= 300 && f->status < 400 && (h = header(f, start, "location")) != NULL) {
        char to[URL_MAX], next[URL_MAX];
        snprintf(to, sizeof to, "%.*s", (int)strcspn(h, "\r\n"), h);
        if (++f->redirects > 8 || url_resolve(f->url, to, next) < 0) {
            fetch_fail(f, "The server sends us round in circles.");
            return;
        }
        if (strncmp(next, "http:", 5)) {
            fetch_fail(f, "The server sends us to a place that this browser does not follow it to.");
            return;
        }
        close(f->fd);
        f->fd = -1;
        strcpy(f->url, next);
        begin(f);
        return;
    }
    if ((h = header(f, start, "content-type")) != NULL) {
        const char *c;
        char line[200];
        copy_token(f->type, (int)sizeof f->type, h, "; ");
        copy_token(line, (int)sizeof line, h, "");
        c = strstr(line, "charset=");
        if (c) copy_token(f->charset, (int)sizeof f->charset, c + 8 + (c[8] == '"'), "\"; ");
    } else {
        strcpy(f->type, "text/html");
    }
    finish(f, start, len);
}

void fetch_step(struct fetch *f)
{
    struct url u;
    char b[400 + URL_MAX];
    long n;

    if (f->done) return;
    url_parse(f->url, &u);
    switch (f->phase) {
    case RESOLVING: {
        struct in_addr ip;
        n = (long)read(f->fd, b, 100);
        if (n < 0 && errno == EAGAIN) return;
        b[n > 0 ? n : 0] = 0;
        b[strcspn(b, "\n")] = 0;
        close(f->fd);
        f->fd = -1;
        if (strncmp(b, "ok ", 3) || !inet_aton(b + 3, &ip)) {
            snprintf(b, sizeof b, "There is no computer called %.100s.", u.host);
            unreachable(f, b);
            return;
        }
        connect_to(f, ip, u.port);
        break;
    }
    case CONNECTING: {
        char port[12] = "";
        if (u.port) sprintf(port, ":%d", u.port);
        n = snprintf(b, sizeof b,
                     "GET %s HTTP/1.1\r\nHost: %s%s\r\nUser-Agent: n2d-browser/1\r\nAccept: text/html, text/*, image/png, image/bmp, */*;q=0.1\r\n"
                     "Connection: close\r\n\r\n", u.path, u.host, port);
        if (write(f->fd, b, (size_t)n) != n) {
            char why[200];
            snprintf(why, sizeof why, "%.100s does not answer: %s", u.host, strerror(errno));
            unreachable(f, why);
            return;
        }
        f->phase = READING;
        f->events = POLLIN;
        break;
    }
    default: {
        int got = 0;
        while (got < 65536) {
            if (!room(f, 8192)) return;
            n = (long)read(f->fd, f->in + f->n, (size_t)(f->cap - f->n - 1));
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && errno == EAGAIN) break;
            if (n < 0 && !f->n) {
                unreachable(f, strerror(errno));
                return;
            }
            if (n <= 0) {
                look(f, 1);
                return;
            }
            f->n += (int)n;
            got += (int)n;
        }
        look(f, 0);
        break;
    }
    }
}
