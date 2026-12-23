/* Host tools of the language model: corpus reading and normalisation.
 *
 * The corpus is a text file of stories separated by lines "<|endoftext|>".
 * Every story is normalised to plain ASCII: typographic quotes, dashes, the
 * ellipsis and non-breaking spaces become their ASCII forms; each line is
 * stripped and its runs of spaces collapsed; empty lines are dropped; lines are
 * joined with '\n'. A story that still holds another non-ASCII byte or a control
 * character is dropped (a handful of the corpus: counted in `dropped`). */
#ifndef LLM_CORPUS_H
#define LLM_CORPUS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct corpus {
    char *text;      /* the normalised stories, each followed by a '\0' */
    size_t n_text;
    size_t *start;   /* offset of every story in text */
    size_t *len;     /* its length without the '\0' */
    size_t n_stories;
    size_t dropped;
};

static inline char *corpus_read_file(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    char *buf;
    long size;
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buf = malloc((size_t)size + 1);
    if (buf && fread(buf, 1, (size_t)size, f) != (size_t)size) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    if (buf) {
        buf[size] = 0;
        *n = (size_t)size;
    }
    return buf;
}

/* Normalise src[0..n) into dst (room for 3 * n + 1 bytes); returns the length, or
 * (size_t)-1 when the story must be dropped. */
static inline size_t corpus_normalise(const unsigned char *src, size_t n, char *dst)
{
    size_t i = 0, o = 0, line_start = 0;
    int space = 0; /* a space is pending inside the current line */
    while (i <= n) {
        int c = i < n ? src[i] : '\n';
        const char *rep = NULL;
        size_t skip = 1;
        if (c >= 0x80) {
            if (i + 2 < n && c == 0xE2 && src[i + 1] == 0x80) {
                switch (src[i + 2]) {
                case 0x9C: case 0x9D: rep = "\""; break;
                case 0x98: case 0x99: rep = "'"; break;
                case 0x93: case 0x94: rep = "-"; break;
                case 0xA6: rep = "..."; break;
                default: break;
                }
                skip = 3;
            } else if (i + 1 < n && c == 0xC2 && src[i + 1] == 0xB4) {
                rep = "'";
                skip = 2;
            } else if (i + 1 < n && c == 0xC2 && src[i + 1] == 0xA0) {
                rep = " ";
                skip = 2;
            }
            if (!rep)
                return (size_t)-1;
        } else if (c == '\r' || c == '\t') {
            rep = " ";
        } else if (c < 0x20 && c != '\n') {
            return (size_t)-1;
        }
        if (c == '\n') {
            if (o > line_start) {
                dst[o++] = '\n';
                line_start = o;
            }
            space = 0;
            i++;
            continue;
        }
        if (!rep) {
            static char one[2];
            one[0] = (char)c;
            rep = one;
        }
        for (; *rep; rep++) {
            if (*rep == ' ') {
                space = 1;
                continue;
            }
            if (space && o > line_start)
                dst[o++] = ' ';
            space = 0;
            dst[o++] = *rep;
        }
        i += skip;
    }
    if (o > 0 && dst[o - 1] == '\n')
        o--;
    return o;
}

static inline int corpus_load(const char *path, struct corpus *c)
{
    static const char sep[] = "<|endoftext|>";
    size_t n, pos = 0, cap = 1024;
    char *raw = corpus_read_file(path, &n);
    memset(c, 0, sizeof *c);
    if (!raw)
        return -1;
    c->text = malloc(3 * n + 2);
    c->start = malloc(cap * sizeof(size_t));
    c->len = malloc(cap * sizeof(size_t));
    if (!c->text || !c->start || !c->len)
        return -1;
    while (pos < n) {
        char *end = strstr(raw + pos, sep);
        size_t stop = end ? (size_t)(end - raw) : n, k;
        k = corpus_normalise((const unsigned char *)raw + pos, stop - pos, c->text + c->n_text);
        if (k == (size_t)-1) {
            c->dropped++;
        } else if (k > 0) {
            if (c->n_stories == cap) {
                cap *= 2;
                c->start = realloc(c->start, cap * sizeof(size_t));
                c->len = realloc(c->len, cap * sizeof(size_t));
                if (!c->start || !c->len)
                    return -1;
            }
            c->start[c->n_stories] = c->n_text;
            c->len[c->n_stories] = k;
            c->n_stories++;
            c->n_text += k;
            c->text[c->n_text++] = 0;
        }
        pos = end ? stop + sizeof sep - 1 : n;
    }
    free(raw);
    return 0;
}

#endif
