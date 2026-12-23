/* Tokenise a corpus for the trainer (docs/LLM.md §3).
 *
 *   encode vocab.bin corpus.txt out.tok
 *
 * out.tok: "N2DTOK01", u32 n_tokens, then n_tokens u16 ids (little-endian): every
 * normalised story (corpus.h) preceded by TOK_EOT. Every story is decoded again
 * and compared with its text (round trip); a mismatch is an error. */
#include "corpus.h"
#include "../../user/llm/tok.h"

#include <stdint.h>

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

int main(int argc, char **argv)
{
    struct tok t;
    struct corpus c;
    uint16_t *out;
    uint8_t *dec;
    size_t s, n = 0, cap, maxlen = 0;
    FILE *f;
    unsigned char hdr[12] = "N2DTOK01";

    if (argc != 4) {
        fprintf(stderr, "usage: encode vocab.bin corpus.txt out.tok\n");
        return 2;
    }
    if (load_vocab(argv[1], &t) != 0) {
        fprintf(stderr, "encode: %s: not a vocabulary\n", argv[1]);
        return 1;
    }
    if (corpus_load(argv[2], &c) != 0) {
        fprintf(stderr, "encode: cannot read %s\n", argv[2]);
        return 1;
    }
    cap = c.n_text + c.n_stories + 1;
    out = malloc(cap * sizeof *out);
    for (s = 0; s < c.n_stories; s++)
        if (c.len[s] > maxlen)
            maxlen = c.len[s];
    dec = malloc(maxlen + 1);
    if (!out || !dec)
        return 1;
    for (s = 0; s < c.n_stories; s++) {
        const uint8_t *p = (const uint8_t *)c.text + c.start[s];
        int k = tok_encode(&t, p, (int)c.len[s], out + n + 1, (int)(cap - n - 1)), i;
        size_t d = 0;
        out[n] = TOK_EOT;
        for (i = 0; i < k; i++) {
            int len;
            const uint8_t *str = tok_str(&t, out[n + 1 + (size_t)i], &len);
            if (d + (size_t)len > c.len[s])
                break;
            memcpy(dec + d, str, (size_t)len);
            d += (size_t)len;
        }
        if (d != c.len[s] || memcmp(dec, p, d) != 0) {
            fprintf(stderr, "encode: story %zu does not round-trip\n", s);
            return 1;
        }
        n += 1 + (size_t)k;
    }
    hdr[8] = (unsigned char)n;
    hdr[9] = (unsigned char)(n >> 8);
    hdr[10] = (unsigned char)(n >> 16);
    hdr[11] = (unsigned char)(n >> 24);
    f = fopen(argv[3], "wb");
    if (!f) {
        fprintf(stderr, "encode: cannot write %s\n", argv[3]);
        return 1;
    }
    fwrite(hdr, 1, 12, f);
    for (s = 0; s < n; s++) {
        fputc(out[s] & 0xff, f);
        fputc(out[s] >> 8, f);
    }
    if (fclose(f) != 0)
        return 1;
    fprintf(stderr, "encode: %zu stories (%zu dropped), %zu tokens, %.3f bytes per token\n",
            c.n_stories, c.dropped, n, (double)(c.n_text - c.n_stories) / (double)(n - c.n_stories));
    return 0;
}
