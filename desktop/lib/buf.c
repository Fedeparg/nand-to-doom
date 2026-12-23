#include "buf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHUNK 4096

struct chunk { int n, lines; char s[CHUNK]; };
struct buf {
    struct chunk **c;
    int count, cap;                     /* chunks: at least one, only a lone one may be empty */
    int len, lines;                     /* lines: newlines */
};

static int count(const char *s, int n)
{
    int k = 0;
    const char *end = s + n;
    while (s < end) k += *s++ == '\n';
    return k;
}

struct buf *buf_new(void)
{
    struct buf *b = calloc(1, sizeof *b);
    if (b) b->c = malloc(16 * sizeof *b->c);
    if (!b || !b->c || !(b->c[0] = calloc(1, sizeof **b->c))) {
        fprintf(stderr, "out of memory\n");
        exit(1);
    }
    b->cap = 16;
    b->count = 1;
    return b;
}

void buf_free(struct buf *b)
{
    int i;
    for (i = 0; i < b->count; i++) free(b->c[i]);
    free(b->c);
    free(b);
}

int buf_len(const struct buf *b) { return b->len; }
int buf_lines(const struct buf *b) { return b->lines + 1; }

/* The chunk that holds offset *at, which becomes relative to it. An offset between two chunks
 * belongs to the second one, the end of the text to the last. */
static int locate(const struct buf *b, int *at)
{
    int i = 0;
    while (i < b->count - 1 && *at >= b->c[i]->n) *at -= b->c[i++]->n;
    return i;
}

int buf_insert(struct buf *b, int at, const char *s, int n)
{
    int i, k, extra, tail;
    struct chunk *c, *old;

    if (n <= 0) return 0;
    i = locate(b, &at);
    if (at == 0 && i > 0 && b->c[i - 1]->n + n <= CHUNK) at = b->c[--i]->n;     /* fits at the end of the one before */
    c = b->c[i];
    if (c->n + n <= CHUNK) {
        memmove(c->s + at + n, c->s + at, (size_t)(c->n - at));
        memcpy(c->s + at, s, (size_t)n);
        k = count(s, n);
        c->n += n;
        c->lines += k;
        b->len += n;
        b->lines += k;
        return 0;
    }
    /* Split at the place and put new chunks, three quarters full, between the halves. */
    tail = c->n - at;
    extra = (n + CHUNK * 3 / 4 - 1) / (CHUNK * 3 / 4) + 1;
    if (b->count + extra > b->cap) {
        int cap = (b->count + extra) * 2;
        struct chunk **p = realloc(b->c, (size_t)cap * sizeof *p);
        if (!p) return -1;
        b->c = p;
        b->cap = cap;
    }
    memmove(&b->c[i + 1 + extra], &b->c[i + 1], (size_t)(b->count - i - 1) * sizeof *b->c);
    for (k = 0; k < extra; k++) {
        b->c[i + 1 + k] = calloc(1, sizeof **b->c);
        if (!b->c[i + 1 + k]) {
            while (k--) free(b->c[i + 1 + k]);
            memmove(&b->c[i + 1], &b->c[i + 1 + extra], (size_t)(b->count - i - 1) * sizeof *b->c);
            return -1;
        }
    }
    b->count += extra;
    old = c;
    b->len += n;
    for (k = 1; n > 0; k++) {
        int m = n < CHUNK * 3 / 4 ? n : CHUNK * 3 / 4;
        c = b->c[i + k];
        memcpy(c->s, s, (size_t)m);
        c->n = m;
        c->lines = count(s, m);
        b->lines += c->lines;
        s += m;
        n -= m;
    }
    c = b->c[i + extra];                /* the tail */
    memcpy(c->s, old->s + at, (size_t)tail);
    c->n = tail;
    c->lines = count(c->s, tail);
    old->n = at;
    old->lines -= c->lines;
    for (k = i + extra; k >= i; k -= extra)     /* either half may be empty */
        if (!b->c[k]->n) {
            free(b->c[k]);
            memmove(&b->c[k], &b->c[k + 1], (size_t)(b->count - k - 1) * sizeof *b->c);
            b->count--;
        }
    return 0;
}

void buf_delete(struct buf *b, int at, int n)
{
    int i, first, gone = 0;

    if (at < 0 || at >= b->len) return;
    if (n > b->len - at) n = b->len - at;
    if (n <= 0) return;
    b->len -= n;
    first = i = locate(b, &at);
    while (n > 0) {
        struct chunk *c = b->c[i];
        int m = c->n - at < n ? c->n - at : n, k = count(c->s + at, m);
        memmove(c->s + at, c->s + at + m, (size_t)(c->n - at - m));
        c->n -= m;
        c->lines -= k;
        b->lines -= k;
        n -= m;
        at = 0;
        i++;
    }
    /* Drop the empty ones and join small neighbours, from the one before the first touched. */
    if (first > 0) first--;
    if (i < b->count) i++;
    {
        int from, to = first;
        for (from = first; from < b->count; from++) {
            struct chunk *c = b->c[from];
            if (from < i && !c->n && b->count - gone > 1) {
                free(c);
                gone++;
                continue;
            }
            if (from < i && to > first && b->c[to - 1]->n + c->n <= CHUNK / 2) {
                memcpy(b->c[to - 1]->s + b->c[to - 1]->n, c->s, (size_t)c->n);
                b->c[to - 1]->n += c->n;
                b->c[to - 1]->lines += c->lines;
                free(c);
                gone++;
                continue;
            }
            b->c[to++] = c;
        }
        b->count = to;
    }
}

int buf_read(const struct buf *b, int at, char *out, int n)
{
    int i, done = 0;
    if (at < 0 || at >= b->len) return 0;
    for (i = locate(b, &at); i < b->count && done < n; i++) {
        int m = b->c[i]->n - at < n - done ? b->c[i]->n - at : n - done;
        memcpy(out + done, b->c[i]->s + at, (size_t)m);
        done += m;
        at = 0;
    }
    return done;
}

int buf_byte(const struct buf *b, int at)
{
    int i;
    if (at < 0 || at >= b->len) return -1;
    i = locate(b, &at);
    return (unsigned char)b->c[i]->s[at];
}

int buf_line_start(const struct buf *b, int line)
{
    int i, at = 0;
    const char *p;
    if (line <= 0) return 0;
    if (line > b->lines) return b->len;
    for (i = 0; line > b->c[i]->lines; i++) {
        line -= b->c[i]->lines;
        at += b->c[i]->n;
    }
    for (p = b->c[i]->s; line; p++) line -= *p == '\n';
    return at + (int)(p - b->c[i]->s);
}

int buf_line_end(const struct buf *b, int line)
{
    return line >= b->lines ? b->len : buf_line_start(b, line + 1) - 1;
}

int buf_line_of(const struct buf *b, int at)
{
    int i, k, line = 0;
    if (at > b->len) at = b->len;
    i = locate(b, &at);
    for (k = 0; k < i; k++) line += b->c[k]->lines;
    return line + count(b->c[i]->s, at);
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

int buf_find(const struct buf *b, int from, const char *needle, int n, int back)
{
    int i, k, fold = 1, base, found = -1, at;

    for (i = 0; i < n; i++)
        if (needle[i] >= 'A' && needle[i] <= 'Z') fold = 0;
    if (n <= 0 || n > b->len) return -1;
    if (from < 0) from = 0;
    if (from > b->len) from = b->len;
    if (back) {
        base = b->len;
        for (i = b->count - 1; i >= 0; i--) {
            const struct chunk *c = b->c[i];
            base -= c->n;
            for (k = c->n - 1; k >= 0; k--) {
                int j;
                if (base + k >= from || base + k + n > b->len) continue;
                if (fold ? lower((unsigned char)c->s[k]) != (unsigned char)needle[0] : c->s[k] != needle[0]) continue;
                for (j = 1; j < n; j++) {
                    int ch = k + j < c->n ? (unsigned char)c->s[k + j] : buf_byte(b, base + k + j);
                    if ((fold ? lower(ch) : ch) != (unsigned char)needle[j]) break;
                }
                if (j == n) return base + k;
            }
        }
        return -1;
    }
    at = from;
    if (at >= b->len) return -1;
    i = locate(b, &at);
    base = from - at;
    for (; i < b->count && found < 0; base += b->c[i++]->n, at = 0) {
        const struct chunk *c = b->c[i];
        for (k = at; k < c->n; k++) {
            int j;
            if (fold ? lower((unsigned char)c->s[k]) != (unsigned char)needle[0] : c->s[k] != needle[0]) continue;
            if (base + k + n > b->len) return -1;
            for (j = 1; j < n; j++) {
                int ch = k + j < c->n ? (unsigned char)c->s[k + j] : buf_byte(b, base + k + j);
                if ((fold ? lower(ch) : ch) != (unsigned char)needle[j]) break;
            }
            if (j == n) return base + k;
        }
    }
    return found;
}
