/* Integer inference engine of the small language model (docs/LLM.md §5).
 *
 * Only integer arithmetic: int8 weights with one scale per row, activations as
 * int32 Q16 (the residual stream) or as "block floating point" vectors (int16
 * mantissas of at most 13 bits and one power-of-two exponent), tables for exp
 * and the sigmoid. The same source is compiled for the host (tests) and by ncc
 * for the machine, and both give the same bits.
 *
 * Model file ("*.q8", written by tools/llm/quant.c), all little-endian:
 *   "N2DLMQ8\0", u32 version = 1, u32 V d L H F T n_merges,
 *   u16 merges[2 * n_merges] (padded to 4 bytes),
 *   i32 exp_tab[LM_EXP_N + 1]   round(2^20 exp(-i / 64))
 *   i32 sig_tab[LM_SIG_N + 1]   round(2^16 sigmoid(-16 + i / 32))
 *   matrices emb[V][d], pos[T][d], per layer wq wk wv wo w1 w3 w2, out[V][d]; each
 *   as i32 sm[rows], i8 se[rows] (padded), i8 w[rows * cols] (padded): row r of the
 *   real matrix is w[r][.] * sm[r] * 2^se[r].
 * The RMSNorm gains are folded into the matrices that follow them, and the
 * attention's 1/sqrt(head size) into wq. */
#ifndef LLM_LM_H
#define LLM_LM_H

#include <stddef.h>
#include <stdint.h>

#define LM_EXP_N 1024 /* exp table: d in [0, 16) in steps of 1/64 */
#define LM_SIG_N 1024 /* sigmoid table: x in [-16, 16) in steps of 1/32 */
#define LM_MANT_MAX 8191

struct lm_mat {
    int rows, cols;
    int8_t *w;
    int32_t *sm;
    int8_t *se;
};

struct lm_layer {
    struct lm_mat wq, wk, wv, wo, w1, w3, w2;
};

struct lm {
    int V, d, L, H, F, T, n_merges;
    uint16_t *merges;
    int32_t *exp_tab, *sig_tab;
    struct lm_mat emb, pos, out;
    struct lm_layer *layer;
    /* state */
    int n_past;           /* tokens fed so far */
    int16_t *kc, *vc;     /* [L][T][d] cached keys and values (mantissas) */
    int8_t *ke, *ve;      /* [L][T][H] their exponents */
    int32_t *x, *q, *k, *v, *att, *h1, *h3, *logits;
    int16_t *m;           /* a block-float vector, up to max(d, F) */
    int32_t *scores;      /* [T] */
};

/* Parse a model file held in memory (the buffer may be freed afterwards).
 * Returns 0, or -1 when the file is not a valid model. */
int lm_load(struct lm *m, const uint8_t *buf, size_t n);
void lm_free(struct lm *m);
void lm_reset(struct lm *m);

/* Feed the next token; m->logits[V] then holds the next-token logits in Q16.
 * Returns -1 when the context (T tokens) is full. */
int lm_step(struct lm *m, int token);
/* The same without computing the logits (for all but the last prompt token). */
int lm_feed(struct lm *m, int token);

/* Sampling: temp_q16 = temperature in Q16 (0 = greedy), topk = 0 for no limit. *rng
 * is the generator state. Deterministic, integer only. */
int lm_sample(const struct lm *m, uint32_t *rng, int32_t temp_q16, int topk);
uint32_t lm_rand(uint32_t *state);

/* exp(-d) in Q20 for d >= 0 in Q16 (0 beyond 16) */
int32_t lm_exp_neg(const struct lm *m, int32_t d);

#endif
