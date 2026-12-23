/* Unit tests of the desktop's pure code: unit NAME [ARGS]; run by tests/desktop/host.py. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../../../desktop/lib/doc.h"
#include "../../../desktop/lib/gfx.h"
#include "../../../desktop/lib/keymap.h"
#include "../../../desktop/lib/vt.h"
#include "../../../desktop/web/fetch.h"
#include "../../../desktop/web/inflate.h"
#include "../../../desktop/web/layout.h"

#define CHECK(c) do { if (!(c)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static unsigned seed = 1;
static int rnd(int n)
{
    seed = seed * 1103515245u + 12345u;
    return n > 0 ? (int)((seed >> 8) % (unsigned)n) : 0;
}

/* ---- buf: against a plain string ---- */

static char *model;
static int mlen;

static void same(const struct buf *b)
{
    static char got[1 << 20];
    int i, line = 0;
    CHECK(buf_len(b) == mlen);
    CHECK(buf_read(b, 0, got, (int)sizeof got) == mlen);
    CHECK(!memcmp(got, model, (size_t)mlen));
    for (i = 0; i < mlen; i++) line += model[i] == '\n';
    CHECK(buf_lines(b) == line + 1);
}

static void text(char *s, int n)
{
    int i;
    for (i = 0; i < n; i++) s[i] = rnd(12) ? (char)("abcXY /*\"\\"[rnd(10)]) : '\n';
}

static void test_buf(void)
{
    static char s[20000];
    struct buf *b = buf_new();
    int step, i;
    model = malloc(1 << 20);
    for (step = 0; step < 5000; step++) {
        int at = rnd(mlen + 1), n = rnd(8) ? rnd(12) : rnd(6) ? rnd(3000) : rnd(20000);
        if (mlen + n < 400000 && (rnd(2) || mlen < 100)) {
            text(s, n);
            buf_insert(b, at, s, n);
            memmove(model + at + n, model + at, (size_t)(mlen - at));
            memcpy(model + at, s, (size_t)n);
            mlen += n;
        } else {
            buf_delete(b, at, n);
            if (n > mlen - at) n = mlen - at;
            memmove(model + at, model + at + n, (size_t)(mlen - at - n));
            mlen -= n;
        }
        if (step % 50 == 0) same(b);
        for (i = 0; i < 3; i++) {
            int p = rnd(mlen + 1), line = 0, k, start, want;
            for (k = 0; k < p; k++) line += model[k] == '\n';
            CHECK(buf_line_of(b, p) == line);
            for (start = p; start > 0 && model[start - 1] != '\n'; start--) {}
            CHECK(buf_line_start(b, line) == start);
            for (k = p; k < mlen && model[k] != '\n'; k++) {}
            CHECK(buf_line_end(b, line) == k);
            CHECK(buf_byte(b, p) == (p < mlen ? (unsigned char)model[p] : -1));
            text(s, 4);
            for (want = p; want + 4 <= mlen && memcmp(model + want, s, 4); want++) {}
            if (memchr(s, 'X', 4) || memchr(s, 'Y', 4)) CHECK(buf_find(b, p, s, 4, 0) == (want + 4 <= mlen ? want : -1));
            for (want = p - 1; want >= 0 && (want + 4 > mlen || memcmp(model + want, s, 4)); want--) {}
            if (memchr(s, 'X', 4) || memchr(s, 'Y', 4)) CHECK(buf_find(b, p, s, 4, 1) == want);
        }
    }
    buf_free(b);
    free(model);
}

/* ---- doc: undo brings back every earlier text; colours equal those of a fresh document ---- */

static struct text all(const struct doc *d)
{
    struct text t = { NULL, 0, 0 };
    text_add(&t, "", 0);
    doc_get(d, 0, buf_len(d->b), &t);
    return t;
}

static void colours_right(struct doc *d)
{
    struct doc *fresh = doc_new();
    struct text t = all(d);
    int line, n = buf_lines(d->b), k = rnd(n);
    doc_set_path(fresh, "x.c");
    doc_insert(fresh, t.s, t.len);
    for (line = rnd(3) ? k : 0; line < n; line += 1 + rnd(20)) {
        struct doc_cell a[60], b[60];
        int i, na, nb;
        d->mark = d->at;
        fresh->mark = fresh->at;
        na = doc_cells(d, line, 0, a, 60);
        nb = doc_cells(fresh, line, 0, b, 60);
        CHECK(na == nb);
        for (i = 0; i < na; i++) CHECK(a[i].ch == b[i].ch && a[i].kind == b[i].kind);
    }
    text_free(&t);
    doc_free(fresh);
}

static void test_doc(void)
{
    static const int keys[] = { K_LEFT, K_RIGHT, K_UP, K_DOWN, K_HOME, K_END, K_PGUP, K_PGDN, K_BACKSPACE, K_DELETE };
    int round, step;
    for (round = 0; round < 25; round++) {
        struct doc *d = doc_new();
        struct text before[40], end;
        int n = 0, i;
        doc_set_path(d, "x.c");
        for (step = 0; step < 400; step++) {
            char s[200];
            int k = rnd(10), len;
            if (step % 10 == 0) before[n++] = all(d);
            if (k < 5) doc_key(d, 0, (unsigned char)"ab/*\"#\n\t (0"[rnd(11)], 0, 10);
            else if (k < 8) doc_key(d, keys[rnd(10)], 0, rnd(4) ? 0 : rnd(2) ? MOD_SHIFT : MOD_SHIFT | MOD_CTRL, 10);
            else if (k == 8) doc_insert(d, s, (text(s, len = rnd(200)), len));
            else doc_move(d, rnd(buf_len(d->b) + 1), rnd(2));
            CHECK(d->at >= 0 && d->at <= buf_len(d->b) && d->mark >= 0 && d->mark <= buf_len(d->b));
            if (rnd(4) == 0) colours_right(d);
        }
        end = all(d);
        for (i = n - 1; i >= 0; i--) {          /* every noted text comes by on the way back */
            struct text t = all(d);
            while (strcmp(t.s, before[i].s) && d->done) {
                doc_undo(d);
                text_free(&t);
                t = all(d);
            }
            /* typing joined into one step may hide one in between; the first is always there */
            if (i == 0) CHECK(!strcmp(t.s, before[i].s) && t.len == 0);
            if (strcmp(t.s, before[i].s)) while (d->done < d->nundo) doc_redo(d);
            text_free(&t);
        }
        colours_right(d);
        while (d->done < d->nundo) doc_redo(d);
        {
            struct text t = all(d);
            CHECK(t.len == end.len && !memcmp(t.s, end.s, (size_t)t.len));
            text_free(&t);
        }
        colours_right(d);
        for (i = 0; i < n; i++) text_free(&before[i]);
        text_free(&end);
        doc_free(d);
    }
    {                                           /* places and particular keys */
        struct doc *d = doc_new();
        struct text t;
        int line, col;
        doc_insert(d, "one\n\ttwo\nthr\303\251e\n", 17);
        doc_where(d, 5, &line, &col);
        CHECK(line == 1 && col == 8);
        CHECK(doc_place(d, 1, 3) == 4 && doc_place(d, 1, 6) == 5 && doc_place(d, 2, 4) == 14 && doc_place(d, 2, 99) == 15);
        doc_move(d, 12, 0);
        doc_key(d, K_RIGHT, 0, 0, 1);
        CHECK(d->at == 14);
        doc_key(d, K_BACKSPACE, 8, 0, 1);
        doc_key(d, 0, 'z', MOD_CTRL, 1);
        t = all(d);
        CHECK(!strcmp(t.s, "one\n\ttwo\nthr\303\251e\n"));
        text_free(&t);
        CHECK(doc_find(d, "TWO", 0) == 0 && doc_find(d, "two", 0) == 1 && d->mark == 5 && d->at == 8);
        doc_free(d);
    }
}

/* ---- vt ---- */

static char *screen_text(struct vt *t)
{
    static struct text out;
    int i;
    out.len = 0;
    text_add(&out, "", 0);
    for (i = 0; i < t->rows; i++) {
        vt_text(t, t->top + i, 0, t->top + i, t->cols, &out);
        text_add(&out, "|", 1);
    }
    return out.s;
}

static void vt_case(int cols, int rows, const char *in, const char *want, int cx, int cy)
{
    struct vt *t = vt_new(cols, rows, 10);
    int i, n = (int)strlen(in);
    for (i = 0; i < n; i++) vt_write(t, in + i, 1);     /* byte by byte: no state is lost in between */
    if (strcmp(screen_text(t), want) || t->cx != cx || t->cy != cy) {
        printf("vt: got  %s at %d,%d\n    want %s at %d,%d\n", screen_text(t), t->cx, t->cy, want, cx, cy);
        exit(1);
    }
    vt_free(t);
}

static void test_vt(void)
{
    struct vt *t;
    struct text s = { NULL, 0, 0 };
    char b[16];
    int i;

    vt_case(5, 3, "ab\r\ncd", "ab|cd||", 2, 1);
    vt_case(5, 3, "abcdefg", "abcde|fg||", 2, 1);
    vt_case(5, 3, "abcde\r\nf", "abcde|f||", 1, 1);                /* no wrap until one more character */
    vt_case(5, 3, "1\n\r2\n\r3\n\r4", "2|3|4|", 1, 2);
    vt_case(5, 3, "\033[2;3Hx\033[Hy\033[9;9Hz", "y|  x|    z|", 5, 2);
    vt_case(5, 3, "abc\033[2D\033[Kx\033[1;1H\033[@", " ax|||", 0, 0);
    vt_case(5, 3, "abcde\033[1;2H\033[2P", "ade|||", 1, 0);
    vt_case(5, 3, "abcde\033[1;2H\033[2X", "a  de|||", 1, 0);
    vt_case(5, 4, "1\r\n2\r\n3\r\n4\033[2;3r\033[2;1H\033M", "1||2|4|", 0, 1);    /* scroll region, backwards */
    vt_case(5, 4, "1\r\n2\r\n3\r\n4\033[2;3r\033[3;1H\n", "1|3||4|", 0, 2);
    vt_case(5, 4, "1\r\n2\r\n3\r\n4\033[2;1H\033[L", "1||2|3|", 0, 1);
    vt_case(5, 4, "1\r\n2\r\n3\r\n4\033[2;1H\033[2M", "1|4|||", 0, 1);
    vt_case(5, 3, "abc\0337\033[3;3H\0338d", "abcd|||", 4, 0);
    vt_case(5, 3, "ab\033[?1049hzz\033[?1049lc", "abc|||", 3, 0);
    vt_case(5, 3, "ab\033[2Jc", "  c|||", 3, 0);
    vt_case(9, 2, "a\tb\033]0;title\007c", "a       b|c|", 1, 1);
    vt_case(9, 2, "\033(0qx\033(Bq\303\261\342\202\254", "\342\224\200\342\224\202q\303\261\342\202\254||", 5, 0);
    vt_case(9, 2, "a\303b\377c", "a\357\277\275b\357\277\275c||", 5, 0);
    vt_case(9, 2, "a\033[12;;x\033[?7l0123456789", "a01234569||", 9, 0);
    vt_case(9, 2, "a\033P junk \033\\b\033#8c", "abc||", 3, 0);
    vt_case(5, 2, "ab\033[99999999999D\033[B\033[Bc", "ab|c|", 1, 1);

    t = vt_new(10, 4, 5);
    for (i = 0; i < 12; i++) {
        char line[20];
        vt_write(t, line, sprintf(line, "%sline %d", i ? "\r\n" : "", i));
    }
    CHECK(t->top == 8 && t->kept == 5 && !vt_line(t, 2));
    vt_text(t, 3, 0, 4, 10, &s);
    CHECK(!strcmp(s.s, "line 3\nline 4"));
    vt_resize(t, 10, 6);                        /* history comes back */
    CHECK(!strcmp(screen_text(t), "line 6|line 7|line 8|line 9|line 10|line 11|") && t->cy == 5 && t->top == 6);
    vt_resize(t, 6, 2);
    CHECK(!strcmp(screen_text(t), "line 1|line 1|") && t->cy == 1 && t->top == 10);
    vt_write(t, "\033[6n\033[c", 7);
    CHECK(!strcmp(t->reply.s, "\033[2;6R\033[?1;2c"));
    CHECK(vt_key(t, K_UP, 0, 0, b) == 3 && !memcmp(b, "\033[A", 3));
    vt_write(t, "\033[?1h", 5);
    CHECK(vt_key(t, K_UP, 0, 0, b) == 3 && !memcmp(b, "\033OA", 3));
    CHECK(vt_key(t, K_RIGHT, 0, MOD_CTRL, b) == 6 && !memcmp(b, "\033[1;5C", 6));
    CHECK(vt_key(t, 0, 'c', MOD_CTRL, b) == 1 && b[0] == 3);
    CHECK(vt_key(t, 0, 0xf1, 0, b) == 2 && !memcmp(b, "\303\261", 2));
    vt_free(t);
    text_free(&s);

    t = vt_new(20, 6, 50);                      /* anything at all must do no harm */
    for (i = 0; i < 300000; i++) {
        static const char some[] = "\033\033\033[[[;;?0123456789ABCDHJKLMPSTXrhlmsu@()78cE\n\r\t\bxyz\303\261";
        char c = rnd(9) ? some[rnd((int)sizeof some - 1)] : (char)rnd(256);
        vt_write(t, &c, 1);
        if (rnd(3000) == 0) vt_resize(t, 1 + rnd(40), 1 + rnd(12));
        t->reply.len = 0;
        CHECK(t->cx >= 0 && t->cx <= t->cols && t->cy >= 0 && t->cy < t->rows);
    }
    screen_text(t);
    vt_free(t);
}

/* ---- keymap ---- */

static void test_keymap(void)
{
    struct keymap k;
    memset(&k, 0, sizeof k);
    CHECK(keymap_key(&k, 0x04, 1) == 'a' && keymap_key(&k, 0x04, 0) == 'a');
    keymap_key(&k, 0xe1, 1);
    CHECK(k.mods == MOD_SHIFT && keymap_key(&k, 0x04, 1) == 'A' && keymap_key(&k, 0x1f, 1) == '@');
    keymap_key(&k, 0xe1, 0);
    k.layout = keymap_layout("es");
    CHECK(k.mods == 0 && keymap_key(&k, 0x33, 1) == 0xf1);
    CHECK(keymap_key(&k, 0x34, 1) == 0 && keymap_key(&k, 0x08, 1) == 0xe9);     /* accent, e */
    keymap_key(&k, 0xe6, 1);
    CHECK(keymap_key(&k, 0x1f, 1) == '@' && keymap_key(&k, 0x08, 1) == 0x20ac);
    keymap_key(&k, 0xe6, 0);
    keymap_key(&k, 0xe0, 1);
    CHECK(keymap_key(&k, 0x06, 1) == 'c');
}

/* ---- the browser's parts, on data from host.py ---- */

static unsigned char *read_all(const char *file, long *len)
{
    FILE *f = fopen(file, "rb");
    unsigned char *p = malloc(1 << 24), *q;
    CHECK(f && p);
    *len = (long)fread(p, 1, 1 << 24, f);
    fclose(f);
    q = malloc((size_t)*len + 1);               /* exactly as large, so that reading past the end is seen */
    memcpy(q, p, (size_t)*len);
    q[*len] = 0;
    free(p);
    return q;
}

static void page(const char *s, int len, int width, struct text *tree, struct text *boxes)
{
    struct document *d = html_parse(s, len, "");
    struct sheet *css = css_new(width);
    struct layout *l;
    struct node *n;
    static color px[320 * 200];
    struct surf surf;
    for (n = d->html; n; n = node_after(n, d->html))
        if (n->tag == TAG_style && n->first) css_add(css, n->first->text, n->first->len);
    layout_controls(d);
    css_apply(css, d);
    l = layout_page(d, width);
    if (tree) html_dump(d->html, 0, tree);
    if (boxes) layout_dump(l, boxes);
    surf_init(&surf, px, 320, 200, 320);
    layout_draw(l, &surf, 0, -rnd(l->h > 0 ? l->h : 1), NULL);
    layout_free(l);
    layout_controls_free(d);
    css_free(css);
    html_free(d);
}

static int web(int argc, char **argv)
{
    long len, n;
    unsigned char *in;
    struct text t = { NULL, 0, 0 };

    if (argc == 4 && !strcmp(argv[1], "url")) {
        char out[URL_MAX];
        puts(url_resolve(argv[2], argv[3], out) < 0 ? "bad" : out);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "fetch")) {       /* unit fetch URL OUT; prints the status, type and error */
        struct fetch *f = fetch_start(argv[2]);
        FILE *o;
        while (!f->done) usleep(1000), fetch_step(f);
        printf("%d %s %s|%s|%s\n", f->status, f->type, f->charset, f->error, f->url);
        o = fopen(argv[3], "wb");
        if (f->body) fwrite(f->body, 1, (size_t)f->len, o);
        fclose(o);
        fetch_free(f);
        return 0;
    }
    if (argc < 3) return -1;
    if (!strcmp(argv[1], "inflate") && argc == 5) {     /* unit inflate IN SIZE OUT */
        long size = atol(argv[3]);
        unsigned char *out = malloc((size_t)size + 1);
        FILE *o = fopen(argv[4], "wb");
        in = read_all(argv[2], &len);
        n = inflate_zlib(in, len, out, size);
        if (n > 0) fwrite(out, 1, (size_t)n, o);
        fclose(o);
        free(out);
        free(in);
        return n < 0 ? 3 : 0;
    }
    if (!strcmp(argv[1], "image") && argc == 4) {       /* unit image IN OUT.ppm */
        struct image im;
        FILE *o;
        int i;
        in = read_all(argv[2], &len);
        i = image_decode(in, len, 0xffffff, &im);
        free(in);
        if (i < 0) return 3;
        o = fopen(argv[3], "wb");
        fprintf(o, "P6\n%d %d\n255\n", im.w, im.h);
        for (i = 0; i < im.w * im.h; i++) fprintf(o, "%c%c%c", (int)(im.px[i] >> 16 & 255), (int)(im.px[i] >> 8 & 255), (int)(im.px[i] & 255));
        fclose(o);
        free(im.px);
        return 0;
    }
    if ((!strcmp(argv[1], "tree") || !strcmp(argv[1], "layout")) && argc == 4) {        /* unit tree|layout FILE WIDTH */
        in = read_all(argv[2], &len);
        page((char *)in, (int)len, atoi(argv[3]), argv[1][0] == 't' ? &t : NULL, argv[1][0] == 't' ? NULL : &t);
        fputs(t.s, stdout);
        text_free(&t);
        free(in);
        return 0;
    }
    if (!strcmp(argv[1], "damage") && argc == 4) {      /* unit damage FILE TIMES: broken pages and pictures do no harm */
        int k, i;
        in = read_all(argv[2], &len);
        for (k = 0; k < atoi(argv[3]); k++) {
            long m = rnd(4) ? len : rnd((int)len + 1);
            unsigned char *c = malloc((size_t)m + 1);
            struct image im;
            seed += (unsigned)k;
            memcpy(c, in, (size_t)m);
            c[m] = 0;
            for (i = rnd(20); i > 0 && m; i--) {
                int at = rnd((int)m);
                if (rnd(2)) c[at] = (unsigned char)(rnd(3) ? "<>/&;\"'{}:.# =!-"[rnd(17)] : rnd(256));
                else memmove(c + at, c + rnd((int)m), 1);
            }
            if (in[0] == '<') page((char *)c, (int)m, 50 + rnd(900), NULL, NULL);
            else if (image_decode(c, m, 0, &im) == 0) free(im.px);
            free(c);
        }
        free(in);
        return 0;
    }
    return -1;
}

int main(int argc, char **argv)
{
    static const struct { const char *name; void (*fn)(void); } tests[] = {
        { "buf", test_buf }, { "doc", test_doc }, { "vt", test_vt }, { "keymap", test_keymap }
    };
    unsigned i;
    int r = web(argc, argv);
    if (r >= 0) return r;
    for (i = 0; i < sizeof tests / sizeof *tests; i++)
        if (argc < 2 || !strcmp(argv[1], tests[i].name)) {
            tests[i].fn();
            printf("ok %s\n", tests[i].name);
        }
    return 0;
}
