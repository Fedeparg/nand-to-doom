/* Byte-level BPE tokenizer of the small language model (docs/LLM.md §3).
 *
 * Token ids: 0..255 are the bytes, TOK_EOT (256) separates stories, and
 * 257 + k is the token made by merge k (the pair merge_a[k], merge_b[k]).
 * Merges never cross a "word" boundary (tok_word_len), and within a word they
 * are applied in rank order, which reproduces the segmentation the trainer
 * (tools/llm/bpe.c) used. Shared by the host tools and /bin/llm: N2D-C. */
#ifndef LLM_TOK_H
#define LLM_TOK_H

#include <stdint.h>

#define TOK_EOT 256
#define TOK_FIRST_MERGE 257
#define TOK_MAX_WORD 64 /* longer words are cut: no merge crosses the cut */

struct tok {
    int n_merges;
    int n_vocab;          /* TOK_FIRST_MERGE + n_merges */
    uint16_t *merge_a;    /* [n_merges] */
    uint16_t *merge_b;
    int32_t *hkey;        /* open addressing: (a << 16 | b) + 1, 0 = empty */
    int32_t *hval;        /* merge rank */
    int hmask;
    uint32_t *str_off;    /* decoded bytes of every token */
    uint16_t *str_len;
    uint8_t *str;
};

/* Length (>= 1) of the word that starts at s[0], at most n and TOK_MAX_WORD bytes.
 * A word is an optional single space followed by a run of letters, a run of digits,
 * a run of bytes >= 0x80, or one other byte; a newline is a word of its own. */
int tok_word_len(const uint8_t *s, int n);

/* pairs = n_merges pairs (a, b). Returns 0, or -1 when out of memory or a pair is
 * invalid (an id not below its own new id). */
int tok_init(struct tok *t, int n_merges, const uint16_t *pairs);
void tok_free(struct tok *t);

/* Rank of the merge of (a, b), or -1. */
int tok_rank(const struct tok *t, int a, int b);

/* Encode one word (as split by tok_word_len) into out[], which must have room for
 * n ids. Returns the number of ids. */
int tok_encode_word(const struct tok *t, const uint8_t *w, int n, uint16_t *out);

/* Encode a whole text. Writes at most max ids; returns how many it would have written. */
int tok_encode(const struct tok *t, const uint8_t *s, int n, uint16_t *out, int max);

/* Bytes of one token (EOT decodes to nothing). */
const uint8_t *tok_str(const struct tok *t, int id, int *len);

#endif
