/* Tokenise a corpus for the trainer (docs/LLM.md §3).
 *
 *   encode vocab.bin corpus.txt out.tok
 *
 * out.tok: "N2DTOK01", u32 n_tokens, then n_tokens u16 ids (little-endian): every
 * normalised story (corpus.h) preceded by TOK_EOT. Every story is decoded again
 * and compared with its text (round trip); a mismatch is an error. Streams: the
 * memory used does not grow with the corpus (the whole TinyStories train file is
 * 2.2 GB). Splits stories exactly as corpus_load does. */
#include "corpus.h"
#include "../../user/llm/tok.h"

#include <stdint.h>

static const char sep[] = "<|endoftext|>";
#define SEPLEN (sizeof sep - 1)

int load_vocab(const char *path, struct tok *t)
{
    size_t n;
    char *buf = corpus_read_file(path, &n);
    uint16_t *pairs;
    int nm, i, r;
    if (!buf || n < 12 || memcmp(buf, "N2DBPE01", 8) != 0)
        return -1;
    nm = (unsigned char)buf[8] | (unsigned char)buf[9] << 8;
    if (n != 12 + 4 * (size_t)nm)
        return -1;
    pairs = malloc(sizeof(uint16_t) * 2 * (size_t)nm + 1);
    for (i = 0; i < 2 * nm; i++)
        pairs[i] = (uint16_t)((unsigned char)buf[12 + 2 * i] | (unsigned char)buf[13 + 2 * i] << 8);
    r = tok_init(t, nm, pairs);
    free(pairs);
    free(buf);
    return r;
}

static struct tok tk;
static FILE *out;
static size_t n_tokens, n_stories, n_dropped, n_bytes;
static char *norm, *dec;
static uint16_t *ids;
static size_t cap;

static void put16(unsigned v)
{
    fputc((int)(v & 0xff), out);
    fputc((int)(v >> 8), out);
}

static void story(const char *raw, size_t n)
{
    size_t k, d = 0;
    int m, i;
    if (n + 2 > cap) {
        cap = 2 * n + 2;
        norm = realloc(norm, cap);
        dec = realloc(dec, cap);
        ids = realloc(ids, cap * sizeof *ids);
        if (!norm || !dec || !ids) {
            fprintf(stderr, "encode: out of memory\n");
            exit(1);
        }
    }
    k = corpus_normalise((const unsigned char *)raw, n, norm); /* never longer than its input */
    if (k == (size_t)-1) {
        n_dropped++;
        return;
    }
    if (k == 0)
        return;
    m = tok_encode(&tk, (const uint8_t *)norm, (int)k, ids, (int)cap);
    for (i = 0; i < m; i++) {
        int len;
        const uint8_t *s = tok_str(&tk, ids[i], &len);
        if (d + (size_t)len > k)
            break;
        memcpy(dec + d, s, (size_t)len);
        d += (size_t)len;
    }
    if (d != k || memcmp(dec, norm, k) != 0) {
        fprintf(stderr, "encode: story %zu does not round-trip\n", n_stories);
        exit(1);
    }
    put16(TOK_EOT);
    for (i = 0; i < m; i++)
        put16(ids[i]);
    n_tokens += 1 + (size_t)m;
    n_stories++;
    n_bytes += k;
}

/* first occurrence of sep in b[0..n), or n */
static size_t find_sep(const char *b, size_t n)
{
    size_t i;
    for (i = 0; i + SEPLEN <= n; i++)
        if (b[i] == '<' && memcmp(b + i, sep, SEPLEN) == 0)
            return i;
    return n;
}

int main(int argc, char **argv)
{
    FILE *in;
    char *buf;
    size_t have = 0, bcap = 1 << 22, got;
    unsigned char hdr[12] = "N2DTOK01";

    if (argc != 4) {
        fprintf(stderr, "usage: encode vocab.bin corpus.txt out.tok\n");
        return 2;
    }
    if (load_vocab(argv[1], &tk) != 0) {
        fprintf(stderr, "encode: %s: not a vocabulary\n", argv[1]);
        return 1;
    }
    in = fopen(argv[2], "rb");
    out = fopen(argv[3], "wb");
    buf = malloc(bcap);
    if (!in || !out || !buf) {
        fprintf(stderr, "encode: cannot open the files\n");
        return 1;
    }
    fwrite(hdr, 1, 12, out); /* the count is written at the end */
    for (;;) {
        size_t at;
        if (have == bcap) {
            bcap *= 2;
            buf = realloc(buf, bcap);
            if (!buf)
                return 1;
        }
        got = fread(buf + have, 1, bcap - have, in);
        have += got;
        /* every complete story in the buffer, then keep the rest */
        {
            size_t pos = 0;
            while ((at = find_sep(buf + pos, have - pos)) < have - pos) {
                story(buf + pos, at);
                pos += at + SEPLEN;
            }
            memmove(buf, buf + pos, have - pos);
            have -= pos;
        }
        if (got == 0)
            break;
    }
    if (have > 0)
        story(buf, have);
    fclose(in);
    if (n_tokens > 0xffffffffu) {
        fprintf(stderr, "encode: too many tokens for the file format\n");
        return 1;
    }
    hdr[8] = (unsigned char)n_tokens;
    hdr[9] = (unsigned char)(n_tokens >> 8);
    hdr[10] = (unsigned char)(n_tokens >> 16);
    hdr[11] = (unsigned char)(n_tokens >> 24);
    if (fseek(out, 0, SEEK_SET) != 0 || fwrite(hdr, 1, 12, out) != 12 || fclose(out) != 0) {
        fprintf(stderr, "encode: cannot write %s\n", argv[3]);
        return 1;
    }
    fprintf(stderr, "encode: %zu stories (%zu dropped), %zu tokens, %.3f bytes per token\n", n_stories,
            n_dropped, n_tokens, (double)n_bytes / (double)(n_tokens - n_stories));
    return 0;
}
