/* Integer inference engine: see lm.h and docs/LLM.md §5.
 *
 * Number formats:
 *   Q16      int32, real = x / 2^16 (residual stream, matmul outputs, logits)
 *   block    int16 mantissas |m| <= LM_MANT_MAX and an exponent e: real = m * 2^(e - 16)
 *            (inputs of every matmul and of the attention products)
 * Signed right shifts go through asr32/asr64 (floor), so the result does not depend
 * on the compiler's choice for negative operands. */
#include "lm.h"

#include <stdlib.h>
#include <string.h>

static int32_t asr32(int32_t x, int s)
{
    return x >= 0 ? x >> s : -(int32_t)((uint32_t)(-(x + 1)) >> s) - 1;
}

static int64_t asr64(int64_t x, int s)
{
    return x >= 0 ? x >> s : -(int64_t)((uint64_t)(-(x + 1)) >> s) - 1;
}

/* x * 2^-s rounded (half up), s may be negative; saturates to int32 */
static int32_t shift_round(int64_t x, int s)
{
    if (s > 0) {
        if (s > 62)
            return 0;
        x = asr64(x + ((int64_t)1 << (s - 1)), s);
    } else if (s < 0) {
        int64_t lim = (int64_t)1 << (31 + s < 0 ? 0 : 31 + s);
        if (s < -31 || x >= lim || x < -lim)
            return x > 0 ? INT32_MAX : x < 0 ? -INT32_MAX : 0;
        x = x * ((int64_t)1 << -s);
    }
    if (x > INT32_MAX)
        return INT32_MAX;
    if (x < -INT32_MAX)
        return -INT32_MAX;
    return (int32_t)x;
}

static int32_t sat_add(int32_t a, int32_t b)
{
    int64_t s = (int64_t)a + b;
    return s > INT32_MAX ? INT32_MAX : s < -INT32_MAX ? -INT32_MAX : (int32_t)s;
}

static uint32_t isqrt64(uint64_t v)
{
    uint64_t r = 0, bit = (uint64_t)1 << 62;
    while (bit > v)
        bit >>= 2;
    while (bit) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)r;
}

/* ------------------------------------------------------------------ loading */

struct reader {
    const uint8_t *p;
    size_t left;
    int bad;
};

static const uint8_t *take(struct reader *r, size_t n)
{
    const uint8_t *p = r->p;
    size_t padded = (n + 3) & ~(size_t)3;
    if (r->bad || padded > r->left) {
        r->bad = 1;
        return NULL;
    }
    r->p += padded;
    r->left -= padded;
    return p;
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int32_t *read_i32(struct reader *r, size_t n)
{
    const uint8_t *p = take(r, 4 * n);
    int32_t *out;
    size_t i;
    if (!p)
        return NULL;
    out = malloc(4 * n + 4);
    if (!out) {
        r->bad = 1;
        return NULL;
    }
    for (i = 0; i < n; i++)
        out[i] = (int32_t)rd32(p + 4 * i);
    return out;
}

static int8_t *read_i8(struct reader *r, size_t n)
{
    const uint8_t *p = take(r, n);
    int8_t *out;
    size_t i;
    if (!p)
        return NULL;
    out = malloc(n + 4);
    if (!out) {
        r->bad = 1;
        return NULL;
    }
    for (i = 0; i < n; i++)
        out[i] = (int8_t)(p[i] < 128 ? (int)p[i] : (int)p[i] - 256);
    return out;
}

/* Rows are kept in groups of four, interleaved element by element
 * (w[r][i], w[r+1][i], w[r+2][i], w[r+3][i], w[r][i+1], ...), so that the matvec
 * loads every activation once for four rows; leftover rows follow as they are. */
static void read_mat(struct reader *r, struct lm_mat *mt, int rows, int cols)
{
    int i, j, g;
    int8_t *plain;
    mt->rows = rows;
    mt->cols = cols;
    mt->sm = read_i32(r, (size_t)rows);
    mt->se = read_i8(r, (size_t)rows);
    plain = read_i8(r, (size_t)rows * (size_t)cols);
    if (r->bad)
        return;
    for (i = 0; i < rows; i++)
        if (mt->sm[i] < 0 || mt->sm[i] >= 32768 || mt->se[i] < -62 || mt->se[i] > 30)
            r->bad = 1;
    mt->w = malloc((size_t)rows * (size_t)cols + 4);
    if (!mt->w) {
        r->bad = 1;
        free(plain);
        return;
    }
    for (g = 0; g + 4 <= rows; g += 4)
        for (i = 0; i < cols; i++)
            for (j = 0; j < 4; j++)
                mt->w[(size_t)g * cols + 4 * (size_t)i + j] = plain[(size_t)(g + j) * cols + i];
    memcpy(mt->w + (size_t)g * cols, plain + (size_t)g * cols, (size_t)(rows - g) * (size_t)cols);
    free(plain);
}

static void free_mat(struct lm_mat *mt)
{
    free(mt->w);
    free(mt->sm);
    free(mt->se);
}

void lm_free(struct lm *m)
{
    int l;
    if (m->layer) {
        for (l = 0; l < m->L; l++) {
            struct lm_layer *y = &m->layer[l];
            free_mat(&y->wq); free_mat(&y->wk); free_mat(&y->wv); free_mat(&y->wo);
            free_mat(&y->w1); free_mat(&y->w3); free_mat(&y->w2);
        }
    }
    free(m->layer);
    free_mat(&m->emb);
    free_mat(&m->pos);
    free_mat(&m->out);
    free(m->merges);
    free(m->exp_tab);
    free(m->sig_tab);
    free(m->kc); free(m->vc); free(m->ke); free(m->ve);
    free(m->x); free(m->q); free(m->k); free(m->v); free(m->att);
    free(m->h1); free(m->h3); free(m->logits); free(m->m); free(m->scores);
    memset(m, 0, sizeof *m);
}

int lm_load(struct lm *m, const uint8_t *buf, size_t n)
{
    struct reader r;
    const uint8_t *h;
    int i, l, big;
    size_t kv;

    memset(m, 0, sizeof *m);
    r.p = buf;
    r.left = n;
    r.bad = 0;
    h = take(&r, 40);
    if (!h || memcmp(h, "N2DLMQ8", 8) != 0 || rd32(h + 8) != 1)
        return -1;
    m->V = (int)rd32(h + 12); m->d = (int)rd32(h + 16); m->L = (int)rd32(h + 20);
    m->H = (int)rd32(h + 24); m->F = (int)rd32(h + 28); m->T = (int)rd32(h + 32);
    m->n_merges = (int)rd32(h + 36);
    /* limits that keep every int32 accumulation in range (docs/LLM.md §5) */
    if (m->V <= 256 || m->V > 4096 || m->n_merges != m->V - 257 || m->d <= 0 || m->d > 2048 ||
        m->L <= 0 || m->L > 64 || m->H <= 0 || m->d % m->H != 0 || m->d / m->H > 32 || m->F <= 0 ||
        m->F > 2048 || m->T <= 1 || m->T > 2047)
        return -1;
    h = take(&r, 4 * (size_t)m->n_merges);
    if (!h)
        return -1;
    m->merges = malloc(4 * (size_t)m->n_merges + 4);
    if (!m->merges)
        return -1;
    for (i = 0; i < 2 * m->n_merges; i++)
        m->merges[i] = (uint16_t)(h[2 * i] | h[2 * i + 1] << 8);
    m->exp_tab = read_i32(&r, LM_EXP_N + 1);
    m->sig_tab = read_i32(&r, LM_SIG_N + 1);
    read_mat(&r, &m->emb, m->V, m->d);
    read_mat(&r, &m->pos, m->T, m->d);
    m->layer = calloc((size_t)m->L, sizeof *m->layer);
    if (!m->layer)
        r.bad = 1;
    for (l = 0; l < m->L && !r.bad; l++) {
        struct lm_layer *y = &m->layer[l];
        read_mat(&r, &y->wq, m->d, m->d);
        read_mat(&r, &y->wk, m->d, m->d);
        read_mat(&r, &y->wv, m->d, m->d);
        read_mat(&r, &y->wo, m->d, m->d);
        read_mat(&r, &y->w1, m->F, m->d);
        read_mat(&r, &y->w3, m->F, m->d);
        read_mat(&r, &y->w2, m->d, m->F);
    }
    read_mat(&r, &m->out, m->V, m->d);
    if (r.bad || r.left != 0) {
        lm_free(m);
        return -1;
    }
    kv = (size_t)m->L * (size_t)m->T;
    big = m->d > m->F ? m->d : m->F;
    m->kc = malloc(kv * (size_t)m->d * sizeof(int16_t));
    m->vc = malloc(kv * (size_t)m->d * sizeof(int16_t));
    m->ke = malloc(kv * (size_t)m->H);
    m->ve = malloc(kv * (size_t)m->H);
    m->x = malloc(sizeof(int32_t) * (size_t)m->d);
    m->q = malloc(sizeof(int32_t) * (size_t)m->d);
    m->k = malloc(sizeof(int32_t) * (size_t)m->d);
    m->v = malloc(sizeof(int32_t) * (size_t)m->d);
    m->att = malloc(sizeof(int32_t) * (size_t)m->d);
    m->h1 = malloc(sizeof(int32_t) * (size_t)m->F);
    m->h3 = malloc(sizeof(int32_t) * (size_t)m->F);
    m->logits = malloc(sizeof(int32_t) * (size_t)m->V);
    m->m = malloc(sizeof(int16_t) * (size_t)big);
    m->scores = malloc(sizeof(int32_t) * (size_t)m->T);
    if (!m->kc || !m->vc || !m->ke || !m->ve || !m->x || !m->q || !m->k || !m->v || !m->att || !m->h1 ||
        !m->h3 || !m->logits || !m->m || !m->scores) {
        lm_free(m);
        return -1;
    }
    m->n_past = 0;
    return 0;
}

void lm_reset(struct lm *m)
{
    m->n_past = 0;
}

/* ------------------------------------------------------------------ kernels */

/* Q16 vector -> block mantissas; returns the exponent */
static int to_block(const int32_t *x, int n, int16_t *out)
{
    int32_t mx = 0;
    int i, k = 0;
    for (i = 0; i < n; i++) {
        int32_t a = x[i] < 0 ? -x[i] : x[i];
        if (a > mx)
            mx = a;
    }
    while (k < 31 && ((int64_t)mx + (k ? (int64_t)1 << (k - 1) : 0)) >> k > LM_MANT_MAX)
        k++;
    for (i = 0; i < n; i++) {
        int32_t v = x[i];
        if (k)
            v = (int32_t)asr64((int64_t)v + ((int64_t)1 << (k - 1)), k);
        if (v > LM_MANT_MAX)
            v = LM_MANT_MAX;
        if (v < -LM_MANT_MAX)
            v = -LM_MANT_MAX;
        out[i] = (int16_t)v;
    }
    return k;
}

static int32_t dequant(const struct lm_mat *mt, int r, int32_t acc, int e)
{
    /* real = acc * sm * 2^se * 2^(e - 16); Q16 = real * 2^16 */
    return shift_round((int64_t)acc * mt->sm[r], -(mt->se[r] + e));
}

/* y[r] (Q16) = row r of mt . the block vector (x, e). The inner loops are the
 * hot spot of the whole program (docs/LLM.md §7). */
static void matvec(const struct lm_mat *mt, const int16_t *x, int e, int32_t *y)
{
    int r, n = mt->cols;
    const int8_t *w = mt->w;
    for (r = 0; r + 4 <= mt->rows; r += 4) {
        const int16_t *p = x, *end4 = x + (n & ~3), *end = x + n;
        int32_t a0 = 0, a1 = 0, a2 = 0, a3 = 0;
        while (p < end4) {
            int32_t v0 = p[0], v1 = p[1], v2 = p[2], v3 = p[3];
            a0 += w[0] * v0;
            a1 += w[1] * v0;
            a2 += w[2] * v0;
            a3 += w[3] * v0;
            a0 += w[4] * v1;
            a1 += w[5] * v1;
            a2 += w[6] * v1;
            a3 += w[7] * v1;
            a0 += w[8] * v2;
            a1 += w[9] * v2;
            a2 += w[10] * v2;
            a3 += w[11] * v2;
            a0 += w[12] * v3;
            a1 += w[13] * v3;
            a2 += w[14] * v3;
            a3 += w[15] * v3;
            w += 16;
            p += 4;
        }
        while (p < end) {
            int32_t v = *p++;
            a0 += w[0] * v;
            a1 += w[1] * v;
            a2 += w[2] * v;
            a3 += w[3] * v;
            w += 4;
        }
        y[r] = dequant(mt, r, a0, e);
        y[r + 1] = dequant(mt, r + 1, a1, e);
        y[r + 2] = dequant(mt, r + 2, a2, e);
        y[r + 3] = dequant(mt, r + 3, a3, e);
    }
    for (; r < mt->rows; r++) {
        int32_t acc = 0;
        int i;
        for (i = 0; i < n; i++)
            acc += w[i] * x[i];
        w += n;
        y[r] = dequant(mt, r, acc, e);
    }
}

/* RMSNorm of the Q16 vector x into block form; returns the exponent.
 * x / rms is computed with one reciprocal per vector: rms = M * 2^k with M in
 * [2^15, 2^16), inv = 2^46 / M in (2^30, 2^31], x / rms (Q16) = x * inv * 2^-(30 + k). */
static int rmsnorm_block(const int32_t *x, int n, int32_t *tmp, int16_t *out)
{
    int64_t ss = 0;
    uint32_t rms, inv;
    int i, k = 0;
    for (i = 0; i < n; i++)
        ss += (int64_t)x[i] * x[i];
    /* mean square in Q32, plus 1e-5 (as in the trainer) */
    rms = isqrt64((uint64_t)(ss / n) + 42950u);
    while (rms < 32768u) {
        rms <<= 1;
        k--;
    }
    while (rms >= 65536u) {
        rms >>= 1;
        k++;
    }
    inv = (uint32_t)(((uint64_t)1 << 46) / rms);
    for (i = 0; i < n; i++)
        tmp[i] = shift_round((int64_t)x[i] * inv, 30 + k);
    return to_block(tmp, n, out);
}

int32_t lm_exp_neg(const struct lm *m, int32_t d)
{
    int idx;
    int32_t fr, a, b;
    if (d <= 0)
        return m->exp_tab[0];
    if (d >= (LM_EXP_N << 10))
        return 0;
    idx = d >> 10;
    fr = d & 1023;
    a = m->exp_tab[idx];
    b = m->exp_tab[idx + 1];
    return a - (((a - b) * fr + 512) >> 10);
}

static int32_t sigmoid_q16(const struct lm *m, int32_t x)
{
    int32_t u, fr, a, b;
    int idx;
    if (x <= -(16 << 16))
        return m->sig_tab[0];
    if (x >= (16 << 16))
        return m->sig_tab[LM_SIG_N];
    u = x + (16 << 16);
    idx = u >> 11;
    fr = u & 2047;
    a = m->sig_tab[idx];
    b = m->sig_tab[idx + 1];
    return a + asr32((b - a) * fr + 1024, 11);
}

static void embed(const struct lm_mat *mt, int row, int32_t *x, int add)
{
    int n = mt->cols, g = row & ~3, i;
    const int8_t *w;
    size_t step;
    int32_t sm = mt->sm[row];
    int s = -(mt->se[row] + 16);
    if (g + 4 <= mt->rows) {
        w = mt->w + (size_t)g * n + (row - g);
        step = 4;
    } else {
        w = mt->w + (size_t)row * n;
        step = 1;
    }
    for (i = 0; i < n; i++) {
        int32_t v = shift_round((int64_t)w[(size_t)i * step] * sm, s);
        x[i] = add ? sat_add(x[i], v) : v;
    }
}

static void attention(struct lm *m, int l)
{
    int d = m->d, H = m->H, hd = d / H, t = m->n_past, h, u, j;
    int16_t *kc = m->kc + (size_t)l * m->T * d, *vc = m->vc + (size_t)l * m->T * d;
    int8_t *ke = m->ke + (size_t)l * m->T * H, *ve = m->ve + (size_t)l * m->T * H;
    int16_t *qm = m->m;
    int32_t *sc = m->scores;

    for (h = 0; h < H; h++) {
        int qe, vmax = -128;
        int32_t mx = INT32_MIN, sum = 0, inv, acc[32];
        ke[t * H + h] = (int8_t)to_block(m->k + h * hd, hd, kc + (size_t)t * d + h * hd);
        ve[t * H + h] = (int8_t)to_block(m->v + h * hd, hd, vc + (size_t)t * d + h * hd);
        qe = to_block(m->q + h * hd, hd, qm);
        for (u = 0; u <= t; u++) {
            const int16_t *k = kc + (size_t)u * d + h * hd;
            int32_t dot = 0, s;
            for (j = 0; j < hd; j++)
                dot += qm[j] * k[j];
            /* Q16 score = dot * 2^(qe - 16) * 2^(ke - 16) * 2^16 */
            s = shift_round(dot, 16 - qe - ke[u * H + h]);
            if (s > (1 << 30))
                s = 1 << 30;
            if (s < -(1 << 30))
                s = -(1 << 30);
            sc[u] = s;
            if (s > mx)
                mx = s;
            if (ve[u * H + h] > vmax)
                vmax = ve[u * H + h];
        }
        for (u = 0; u <= t; u++) {
            sc[u] = lm_exp_neg(m, mx - sc[u]); /* Q20, the maximum is 2^20 */
            sum += sc[u];
        }
        inv = (int32_t)(((int64_t)1 << 35) / sum); /* 2^15 / (sum in units of 2^20) in Q15 */
        for (j = 0; j < hd; j++)
            acc[j] = 0;
        for (u = 0; u <= t; u++) {
            int32_t p = ((sc[u] >> 5) * inv) >> 15; /* Q15, the weights sum to about 2^15 */
            const int16_t *v = vc + (size_t)u * d + h * hd;
            p >>= vmax - ve[u * H + h];
            if (p == 0)
                continue;
            for (j = 0; j < hd; j++)
                acc[j] += p * v[j];
        }
        /* real = acc / 2^15 * 2^(vmax - 16) */
        for (j = 0; j < hd; j++)
            m->att[h * hd + j] = shift_round(acc[j], 15 - vmax);
    }
}

static int forward(struct lm *m, int token, int logits)
{
    int d = m->d, F = m->F, l, i, e;
    if (m->n_past >= m->T || token < 0 || token >= m->V)
        return -1;
    embed(&m->emb, token, m->x, 0);
    embed(&m->pos, m->n_past, m->x, 1);
    for (l = 0; l < m->L; l++) {
        struct lm_layer *y = &m->layer[l];
        e = rmsnorm_block(m->x, d, m->att, m->m);
        matvec(&y->wq, m->m, e, m->q);
        matvec(&y->wk, m->m, e, m->k);
        matvec(&y->wv, m->m, e, m->v);
        attention(m, l);
        e = to_block(m->att, d, m->m);
        matvec(&y->wo, m->m, e, m->q);
        for (i = 0; i < d; i++)
            m->x[i] = sat_add(m->x[i], m->q[i]);
        e = rmsnorm_block(m->x, d, m->att, m->m);
        matvec(&y->w1, m->m, e, m->h1);
        matvec(&y->w3, m->m, e, m->h3);
        for (i = 0; i < F; i++) {
            int32_t a = m->h1[i];
            int32_t silu = (int32_t)asr64((int64_t)a * sigmoid_q16(m, a) + 32768, 16);
            m->h1[i] = shift_round((int64_t)silu * m->h3[i], 16);
        }
        e = to_block(m->h1, F, m->m);
        matvec(&y->w2, m->m, e, m->q);
        for (i = 0; i < d; i++)
            m->x[i] = sat_add(m->x[i], m->q[i]);
    }
    if (logits) {
        e = rmsnorm_block(m->x, d, m->att, m->m);
        matvec(&m->out, m->m, e, m->logits);
    }
    m->n_past++;
    return 0;
}

int lm_step(struct lm *m, int token)
{
    return forward(m, token, 1);
}

int lm_feed(struct lm *m, int token)
{
    return forward(m, token, 0);
}

/* ------------------------------------------------------------------ sampling */

uint32_t lm_rand(uint32_t *state)
{
    uint32_t z = (*state += 0x9E3779B9u);
    z = (z ^ (z >> 16)) * 0x85EBCA6Bu;
    z = (z ^ (z >> 13)) * 0xC2B2AE35u;
    return z ^ (z >> 16);
}

int lm_sample(const struct lm *m, uint32_t *rng, int32_t temp_q16, int topk)
{
    const int32_t *z = m->logits;
    int V = m->V, i, best = 0;
    int32_t mx = z[0], cut = INT32_MIN, inv;
    uint32_t sum = 0, r;
    for (i = 1; i < V; i++)
        if (z[i] > mx) {
            mx = z[i];
            best = i;
        }
    if (temp_q16 <= 0)
        return best;
    if (topk > 0 && topk < V) {
        /* the k-th largest logit: keep the k largest in a sorted array */
        int32_t top[256];
        int n = 0, j;
        if (topk > 256)
            topk = 256;
        for (i = 0; i < V; i++) {
            if (n == topk && z[i] <= top[n - 1])
                continue;
            j = n < topk ? n++ : n - 1;
            while (j > 0 && top[j - 1] < z[i]) {
                top[j] = top[j - 1];
                j--;
            }
            top[j] = z[i];
        }
        cut = top[n - 1];
    }
    if (temp_q16 < 656)
        temp_q16 = 656; /* 0.01 */
    inv = (int32_t)(((int64_t)1 << 32) / temp_q16); /* 1/temp in Q16 */
    for (i = 0; i < V; i++) {
        int64_t dd;
        if (z[i] < cut)
            continue;
        dd = (int64_t)(mx - z[i]) * inv >> 16;
        if (dd < (LM_EXP_N << 10))
            sum += (uint32_t)lm_exp_neg(m, (int32_t)dd);
    }
    r = lm_rand(rng) % sum;
    for (i = 0; i < V; i++) {
        int64_t dd;
        uint32_t p;
        if (z[i] < cut)
            continue;
        dd = (int64_t)(mx - z[i]) * inv >> 16;
        if (dd >= (LM_EXP_N << 10))
            continue;
        p = (uint32_t)lm_exp_neg(m, (int32_t)dd);
        if (r < p)
            return i;
        r -= p;
    }
    return best;
}
