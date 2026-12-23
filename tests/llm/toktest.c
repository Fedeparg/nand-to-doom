/* Tokenizer tests (user/llm/tok.c), with the vocabulary of a float model file.
 *
 *   toktest model.f16 text.txt
 *
 * 1. decode(encode(s)) == s for the text, for every byte value and for random
 *    byte strings;
 * 2. tok_encode_word agrees with a slow, independent statement of BPE: apply
 *    merge 0 everywhere in the word (left to right), then merge 1, and so on;
 * 3. encoding never produces TOK_EOT or an id outside the vocabulary. */
#include "../../tools/llm/model.h"
#include "../../user/llm/tok.h"

static int failures;

static void check_roundtrip(const struct tok *t, const uint8_t *s, int n, const char *what)
{
    int k = tok_encode(t, s, n, NULL, 0), i, d = 0;
    uint16_t *ids = malloc(sizeof(uint16_t) * (size_t)(k + 1));
    uint8_t *dec = malloc((size_t)n + 1);
    tok_encode(t, s, n, ids, k);
    for (i = 0; i < k; i++) {
        int len;
        const uint8_t *str;
        if (ids[i] >= t->n_vocab || ids[i] == TOK_EOT) {
            printf("FAIL %s: bad id %d\n", what, ids[i]);
            failures++;
            break;
        }
        str = tok_str(t, ids[i], &len);
        if (d + len > n) {
            d = n + 1;
            break;
        }
        memcpy(dec + d, str, (size_t)len);
        d += len;
    }
    if (d != n || memcmp(dec, s, (size_t)n) != 0) {
        printf("FAIL %s: round trip\n", what);
        failures++;
    }
    free(ids);
    free(dec);
}

/* the slow statement of BPE */
static int slow_word(const struct tok *t, const uint8_t *w, int n, uint16_t *out)
{
    int len = n, i, k;
    for (i = 0; i < n; i++)
        out[i] = w[i];
    for (k = 0; k < t->n_merges; k++) {
        int o = 0;
        for (i = 0; i < len; i++) {
            if (i + 1 < len && out[i] == t->merge_a[k] && out[i + 1] == t->merge_b[k]) {
                out[o++] = (uint16_t)(TOK_FIRST_MERGE + k);
                i++;
            } else {
                out[o++] = out[i];
            }
        }
        len = o;
    }
    return len;
}

static void check_words(const struct tok *t, const uint8_t *s, int n, long *words)
{
    int pos = 0;
    uint16_t a[TOK_MAX_WORD], b[TOK_MAX_WORD];
    while (pos < n) {
        int wl = tok_word_len(s + pos, n - pos), ka, kb;
        ka = tok_encode_word(t, s + pos, wl, a);
        kb = slow_word(t, s + pos, wl, b);
        if (ka != kb || memcmp(a, b, sizeof(uint16_t) * (size_t)ka) != 0) {
            printf("FAIL word '%.*s': fast and slow BPE differ\n", wl, (const char *)s + pos);
            failures++;
        }
        pos += wl;
        (*words)++;
    }
}

int main(int argc, char **argv)
{
    struct config c;
    struct tok t;
    uint16_t *pairs;
    float *params;
    int nm, i, j;
    size_t n;
    char *text;
    uint8_t all[256], rnd[300];
    uint32_t st = 12345;
    long words = 0;

    if (argc != 3 || model_read_f16(argv[1], &c, &nm, &pairs, &params) != 0) {
        fprintf(stderr, "usage: toktest model.f16 text.txt\n");
        return 2;
    }
    if (tok_init(&t, nm, pairs) != 0) {
        printf("FAIL: tok_init rejects the model's merges\n");
        return 1;
    }
    text = read_file(argv[2], &n);
    if (!text)
        return 2;
    check_roundtrip(&t, (const uint8_t *)text, (int)n, "text");
    check_words(&t, (const uint8_t *)text, (int)n, &words);
    for (i = 0; i < 256; i++)
        all[i] = (uint8_t)i;
    check_roundtrip(&t, all, 256, "all bytes");
    check_words(&t, all, 256, &words);
    for (j = 0; j < 2000; j++) {
        int len = (int)(st % 300);
        for (i = 0; i < len; i++) {
            st = st * 1664525u + 1013904223u;
            /* mostly letters and spaces, so that merges happen; sometimes anything */
            rnd[i] = (uint8_t)((st >> 24) % 4 == 0 ? (st >> 8) & 0xff : " etaoinshrdlu\n.,"[(st >> 12) % 16]);
        }
        st = st * 1664525u + 1013904223u;
        check_roundtrip(&t, rnd, len, "random bytes");
        check_words(&t, rnd, len, &words);
    }
    {
        static const char *edge[] = {"", " ", "  ", "\n\n", " \n ", "a", "Once upon a time",
                                     "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                                     "123456789012345678901234567890", "\"Hi!\" she said.", "\xff\xfe\x80 x"};
        for (i = 0; i < (int)(sizeof edge / sizeof edge[0]); i++) {
            check_roundtrip(&t, (const uint8_t *)edge[i], (int)strlen(edge[i]), edge[i]);
            check_words(&t, (const uint8_t *)edge[i], (int)strlen(edge[i]), &words);
        }
    }
    printf("toktest: vocabulary %d, %ld words compared with the slow BPE, %d failures\n", t.n_vocab, words,
           failures);
    tok_free(&t);
    free(pairs);
    free(params);
    free(text);
    return failures ? 1 : 0;
}
