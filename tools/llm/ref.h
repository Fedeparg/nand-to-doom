/* Float reference inference (host only, double precision): the model exactly
 * as the trainer defines it (tools/llm/train.c), one token at a time with a
 * key/value cache. The judge of the integer engine (user/llm/lm.c). */
#ifndef LLM_REF_H
#define LLM_REF_H

#include "model.h"

#include <math.h>

struct ref {
    struct config c;
    struct layout lo;
    float *p;
    double *kc, *vc; /* [L][T][d] */
    double *x, *n, *q, *k, *v, *a, *h1, *h3, *logits, *sc;
    int n_past;
};

static inline int ref_load(struct ref *r, const char *path, int *n_merges, uint16_t **pairs)
{
    size_t kv, d;
    memset(r, 0, sizeof *r);
    if (model_read_f16(path, &r->c, n_merges, pairs, &r->p) != 0)
        return -1;
    layout_init(&r->lo, &r->c);
    d = (size_t)r->c.d;
    kv = (size_t)r->c.L * (size_t)r->c.T * d;
    r->kc = malloc(sizeof(double) * kv);
    r->vc = malloc(sizeof(double) * kv);
    r->x = malloc(sizeof(double) * d);
    r->n = malloc(sizeof(double) * d);
    r->q = malloc(sizeof(double) * d);
    r->k = malloc(sizeof(double) * d);
    r->v = malloc(sizeof(double) * d);
    r->a = malloc(sizeof(double) * d);
    r->h1 = malloc(sizeof(double) * (size_t)r->c.F);
    r->h3 = malloc(sizeof(double) * (size_t)r->c.F);
    r->logits = malloc(sizeof(double) * (size_t)r->c.V);
    r->sc = malloc(sizeof(double) * (size_t)r->c.T);
    return 0;
}

static inline void ref_norm(const double *x, const float *g, double *y, int d)
{
    double ss = 0, rr;
    int i;
    for (i = 0; i < d; i++)
        ss += x[i] * x[i];
    rr = 1.0 / sqrt(ss / d + 1e-5);
    for (i = 0; i < d; i++)
        y[i] = x[i] * rr * g[i];
}

static inline void ref_matvec(const float *w, const double *x, double *y, int rows, int cols)
{
    int r, i;
    for (r = 0; r < rows; r++) {
        double s = 0;
        const float *wr = w + (size_t)r * cols;
        for (i = 0; i < cols; i++)
            s += wr[i] * x[i];
        y[r] = s;
    }
}

/* Feed a token; r->logits then holds the next-token logits. -1 when full. */
static inline int ref_step(struct ref *r, int tok)
{
    const struct config *c = &r->c;
    int d = c->d, F = c->F, H = c->H, hd = d / H, t = r->n_past, l, i, h, u, j;
    const float *P = r->p;
    if (t >= c->T || tok < 0 || tok >= c->V)
        return -1;
    for (i = 0; i < d; i++)
        r->x[i] = (double)P[r->lo.emb + (size_t)tok * d + i] + P[r->lo.pos + (size_t)t * d + i];
    for (l = 0; l < c->L; l++) {
        const struct layer_off *o = &r->lo.l[l];
        double *kc = r->kc + (size_t)l * c->T * d, *vc = r->vc + (size_t)l * c->T * d;
        ref_norm(r->x, P + o->g1, r->n, d);
        ref_matvec(P + o->wq, r->n, r->q, d, d);
        ref_matvec(P + o->wk, r->n, kc + (size_t)t * d, d, d);
        ref_matvec(P + o->wv, r->n, vc + (size_t)t * d, d, d);
        for (h = 0; h < H; h++) {
            double mx = -1e300, sum = 0;
            for (u = 0; u <= t; u++) {
                double s = 0;
                for (j = 0; j < hd; j++)
                    s += r->q[h * hd + j] * kc[(size_t)u * d + h * hd + j];
                s /= sqrt((double)hd);
                r->sc[u] = s;
                if (s > mx)
                    mx = s;
            }
            for (u = 0; u <= t; u++) {
                r->sc[u] = exp(r->sc[u] - mx);
                sum += r->sc[u];
            }
            for (j = 0; j < hd; j++) {
                double s = 0;
                for (u = 0; u <= t; u++)
                    s += r->sc[u] * vc[(size_t)u * d + h * hd + j];
                r->a[h * hd + j] = s / sum;
            }
        }
        ref_matvec(P + o->wo, r->a, r->q, d, d);
        for (i = 0; i < d; i++)
            r->x[i] += r->q[i];
        ref_norm(r->x, P + o->g2, r->n, d);
        ref_matvec(P + o->w1, r->n, r->h1, F, d);
        ref_matvec(P + o->w3, r->n, r->h3, F, d);
        for (i = 0; i < F; i++)
            r->h1[i] = r->h1[i] / (1 + exp(-r->h1[i])) * r->h3[i];
        ref_matvec(P + o->w2, r->h1, r->q, d, F);
        for (i = 0; i < d; i++)
            r->x[i] += r->q[i];
    }
    ref_norm(r->x, P + r->lo.gf, r->n, d);
    ref_matvec(P + r->lo.emb, r->n, r->logits, c->V, d);
    r->n_past++;
    return 0;
}

#endif
