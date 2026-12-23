/* Trainer of the language model (docs/LLM.md §4): forward pass, manual
 * backpropagation and AdamW, on the host CPU, in float (REAL=double for the
 * gradient check). Deterministic: the batch of step s is a function of the seed
 * and s only, every thread owns a fixed slice of the batch and its own gradient
 * buffer, and the slices are summed in a fixed order. A run stops by itself when
 * its time budget is spent and writes a checkpoint; the next run resumes from it
 * and continues exactly as an uninterrupted run would.
 *
 *   train -ckpt C -data train.tok [-valid valid.tok] [options]   train (new or resumed)
 *   train -ckpt C -export model.f16 -vocab vocab.bin             write the float model
 *   train -gradcheck                                             (build with -DREAL=double)
 * Options for a new checkpoint: -V -d -L -H -F -T (architecture), -B (sequences per
 * step), -steps, -lr, -warmup, -wd, -seed. For every run: -threads (2), -time SECONDS
 * (budget; 0 = none), -eval-every N, -eval-seqs N, -save-every SECONDS.
 * Exit status: 0 = trained to the last step, 3 = paused by the time budget. */
#include "model.h"

#include <math.h>
#include <pthread.h>
#include <time.h>

#ifndef REAL
#define REAL float
#endif
typedef REAL real;

#define EPS 1e-5

struct hyper {
    int B, steps, warmup;
    double lr, wd, beta1, beta2, adam_eps, clip, min_lr_frac;
    uint64_t seed;
};

/* ---------------------------------------------------------------- data */

struct data {
    uint16_t *tok;
    size_t n;
    size_t *starts; /* positions of TOK_EOT that have T + 1 tokens after them */
    size_t n_starts;
};

static int data_load(const char *path, int T, int V, struct data *d)
{
    FILE *f = fopen(path, "rb");
    unsigned char hdr[12];
    size_t i, cap;
    unsigned char *buf;
    memset(d, 0, sizeof *d);
    if (!f || fread(hdr, 1, 12, f) != 12 || memcmp(hdr, "N2DTOK01", 8) != 0)
        return -1;
    d->n = get_u32(hdr + 8);
    d->tok = malloc(d->n * sizeof *d->tok);
    buf = malloc(2 * d->n);
    if (!d->tok || !buf || fread(buf, 2, d->n, f) != d->n)
        return -1;
    fclose(f);
    cap = 1024;
    d->starts = malloc(cap * sizeof *d->starts);
    for (i = 0; i < d->n; i++) {
        d->tok[i] = (uint16_t)(buf[2 * i] | buf[2 * i + 1] << 8);
        if (d->tok[i] >= V)
            return -1;
        if (d->tok[i] == 256 && i + (size_t)T + 1 <= d->n) {
            if (d->n_starts == cap) {
                cap *= 2;
                d->starts = realloc(d->starts, cap * sizeof *d->starts);
            }
            d->starts[d->n_starts++] = i;
        }
    }
    free(buf);
    return d->n_starts > 0 ? 0 : -1;
}

static uint64_t splitmix(uint64_t x)
{
    x += 0x9E3779B97F4A7C15u;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9u;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBu;
    return x ^ (x >> 31);
}

/* ---------------------------------------------------------------- model state */

static struct config cfg;
static struct layout lo;
static real *params, *wt; /* wt: every matrix transposed ([in][out]), same offsets */
static int nthreads = 2;

struct acts {
    real *x, *r1, *n1, *q, *k, *v, *kt, *vt, *p, *a, *xm, *r2, *n2, *h1, *h3, *sg, *g;
};

struct work {
    struct acts *la;
    real *xf, *rf, *nf, *logits;
    real *dx, *dxm, *dn, *dq, *dk, *dv, *da, *dh1, *dh3, *dg, *tmp;
    real *grad;
    double loss;
    const uint16_t *const *seqs; /* this thread's sequences, T + 1 tokens each */
    int n_seqs;
    int backward;
};

static real *zalloc(size_t n)
{
    real *p = calloc(n ? n : 1, sizeof(real));
    if (!p) {
        fprintf(stderr, "train: out of memory\n");
        exit(1);
    }
    return p;
}

static void work_init(struct work *w)
{
    size_t T = (size_t)cfg.T, d = (size_t)cfg.d, F = (size_t)cfg.F, H = (size_t)cfg.H;
    int l;
    w->la = calloc((size_t)cfg.L, sizeof *w->la);
    for (l = 0; l < cfg.L; l++) {
        struct acts *a = &w->la[l];
        a->x = zalloc(T * d); a->r1 = zalloc(T); a->n1 = zalloc(T * d);
        a->q = zalloc(T * d); a->k = zalloc(T * d); a->v = zalloc(T * d);
        a->kt = zalloc(T * d); a->vt = zalloc(T * d); a->sg = zalloc(T * F);
        a->p = zalloc(H * T * T); a->a = zalloc(T * d); a->xm = zalloc(T * d);
        a->r2 = zalloc(T); a->n2 = zalloc(T * d);
        a->h1 = zalloc(T * F); a->h3 = zalloc(T * F); a->g = zalloc(T * F);
    }
    w->xf = zalloc(T * d); w->rf = zalloc(T); w->nf = zalloc(T * d);
    w->logits = zalloc(T * (size_t)cfg.V);
    w->dx = zalloc(T * d); w->dxm = zalloc(T * d); w->dn = zalloc(T * d);
    w->dq = zalloc(T * d); w->dk = zalloc(T * d); w->dv = zalloc(T * d); w->da = zalloc(T * d);
    w->dh1 = zalloc(T * F); w->dh3 = zalloc(T * F); w->dg = zalloc(T * F);
    w->tmp = zalloc(T > F ? T : F);
    w->grad = zalloc(lo.total);
}

/* ---------------------------------------------------------------- kernels */

/* y[0..n) += a * x[0..n) */
static void axpy(real *restrict y, real a, const real *restrict x, int n)
{
    int i;
    for (i = 0; i < n; i++)
        y[i] += a * x[i];
}

/* C[m][n] += sum_k A(m,k) B[k][n], with A(m,k) = A[m * sam + k * sak], B and C row-major
 * with row strides ldb and ldc. Blocks of 4 x 16 results stay in registers while k
 * runs; every element of C is summed in the order k = 0, 1, ... and then added. */
#define MB 4
#define NB 16
static void gemm(real *C, int ldc, const real *A, int sam, int sak, const real *B, int ldb, int M, int K, int N)
{
    int m, n, k, j;
    for (n = 0; n + NB <= N; n += NB) {
        for (m = 0; m + MB <= M; m += MB) {
            /* this exact shape (a 2-D array, constant bounds) is what GCC keeps in
             * vector registers; other spellings were 10x slower (docs/LLM.md §4) */
            real acc[MB][NB];
            const real *a = A + (size_t)m * sam, *b = B + n;
            int r;
            for (r = 0; r < MB; r++)
                for (j = 0; j < NB; j++)
                    acc[r][j] = 0;
            for (k = 0; k < K; k++) {
                for (r = 0; r < MB; r++) {
                    real av = a[r * sam];
                    for (j = 0; j < NB; j++)
                        acc[r][j] += av * b[j];
                }
                a += sak;
                b += ldb;
            }
            for (r = 0; r < MB; r++)
                for (j = 0; j < NB; j++)
                    C[(size_t)(m + r) * ldc + n + j] += acc[r][j];
        }
        for (; m < M; m++)
            for (j = n; j < n + NB; j++) {
                real acc = 0;
                for (k = 0; k < K; k++)
                    acc += A[(size_t)m * sam + (size_t)k * sak] * B[(size_t)k * ldb + j];
                C[(size_t)m * ldc + j] += acc;
            }
    }
    for (m = 0; m < M; m++)
        for (j = n; j < N; j++) {
            real acc = 0;
            for (k = 0; k < K; k++)
                acc += A[(size_t)m * sam + (size_t)k * sak] * B[(size_t)k * ldb + j];
            C[(size_t)m * ldc + j] += acc;
        }
}

/* Y[T][out] = X[T][in] W^T, given WT[in][out] */
static void mm_fwd(real *Y, const real *X, const real *WT, int T, int in, int out)
{
    memset(Y, 0, sizeof(real) * (size_t)T * (size_t)out);
    gemm(Y, out, X, in, 1, WT, out, T, in, out);
}

/* dX[T][in] += dY[T][out] W, W[out][in] */
static void mm_bwd_x(real *dX, const real *dY, const real *W, int T, int in, int out)
{
    gemm(dX, in, dY, out, 1, W, in, T, out, in);
}

/* dW[out][in] += dY[T][out]^T X[T][in] */
static void mm_bwd_w(real *dW, const real *dY, const real *X, int T, int in, int out)
{
    gemm(dW, in, dY, 1, out, X, in, out, T, in);
}

/* exp in the working precision: expf for float (several times faster than exp) */
static real rexp(real x)
{
    return sizeof(real) == sizeof(float) ? (real)expf((float)x) : (real)exp((double)x);
}

static void rmsnorm_fwd(real *y, real *r, const real *x, const real *g, int T, int d)
{
    int t, i;
    for (t = 0; t < T; t++) {
        const real *xt = x + (size_t)t * d;
        real *yt = y + (size_t)t * d;
        double ss = 0;
        real rt;
        for (i = 0; i < d; i++)
            ss += (double)xt[i] * xt[i];
        rt = (real)(1.0 / sqrt(ss / d + EPS));
        r[t] = rt;
        for (i = 0; i < d; i++)
            yt[i] = xt[i] * rt * g[i];
    }
}

/* dx += d(norm)/dx · dy ; dg += ... */
static void rmsnorm_bwd(real *dx, real *dg, const real *dy, const real *x, const real *r, const real *g,
                        int T, int d)
{
    int t, i;
    for (t = 0; t < T; t++) {
        const real *xt = x + (size_t)t * d, *dyt = dy + (size_t)t * d;
        real *dxt = dx + (size_t)t * d, rt = r[t];
        double dot = 0;
        for (i = 0; i < d; i++) {
            real xh = xt[i] * rt;
            dg[i] += dyt[i] * xh;
            dot += (double)(dyt[i] * g[i]) * xh;
        }
        dot /= d;
        for (i = 0; i < d; i++) {
            real xh = xt[i] * rt;
            dxt[i] += rt * (dyt[i] * g[i] - xh * (real)dot);
        }
    }
}

/* kt, vt: per head [hd][T], so that the loops over positions are contiguous */
static void attention_fwd(struct acts *a, int T)
{
    int d = cfg.d, H = cfg.H, hd = d / H, h, t, u, j;
    real scale = (real)(1.0 / sqrt((double)hd));
    for (h = 0; h < H; h++)
        for (j = 0; j < hd; j++)
            for (u = 0; u < T; u++) {
                a->kt[((size_t)h * hd + j) * T + u] = a->k[(size_t)u * d + h * hd + j];
                a->vt[((size_t)h * hd + j) * T + u] = a->v[(size_t)u * d + h * hd + j];
            }
    for (h = 0; h < H; h++) {
        for (t = 0; t < T; t++) {
            const real *q = a->q + (size_t)t * d + h * hd;
            real *p = a->p + ((size_t)h * T + t) * T, mx, sum = 0;
            real *out = a->a + (size_t)t * d + h * hd;
            for (u = 0; u <= t; u++)
                p[u] = 0;
            for (j = 0; j < hd; j++)
                axpy(p, q[j] * scale, a->kt + ((size_t)h * hd + j) * T, t + 1);
            mx = p[0];
            for (u = 1; u <= t; u++)
                if (p[u] > mx)
                    mx = p[u];
            for (u = 0; u <= t; u++) {
                p[u] = rexp(p[u] - mx);
                sum += p[u];
            }
            for (u = 0; u <= t; u++)
                p[u] /= sum;
            for (j = 0; j < hd; j++)
                out[j] = 0;
            for (u = 0; u <= t; u++)
                axpy(out, p[u], a->v + (size_t)u * d + h * hd, hd);
        }
    }
}

static void attention_bwd(struct work *w, struct acts *a, int T)
{
    int d = cfg.d, H = cfg.H, hd = d / H, h, t, u, j;
    real scale = (real)(1.0 / sqrt((double)hd));
    real *dp = w->tmp;
    memset(w->dq, 0, sizeof(real) * (size_t)T * d);
    memset(w->dk, 0, sizeof(real) * (size_t)T * d);
    memset(w->dv, 0, sizeof(real) * (size_t)T * d);
    for (h = 0; h < H; h++) {
        for (t = 0; t < T; t++) {
            const real *p = a->p + ((size_t)h * T + t) * T, *da = w->da + (size_t)t * d + h * hd;
            const real *q = a->q + (size_t)t * d + h * hd;
            real *dq = w->dq + (size_t)t * d + h * hd, dot = 0;
            for (u = 0; u <= t; u++)
                dp[u] = 0;
            for (j = 0; j < hd; j++)
                axpy(dp, da[j], a->vt + ((size_t)h * hd + j) * T, t + 1);
            for (u = 0; u <= t; u++)
                dot += p[u] * dp[u];
            for (u = 0; u <= t; u++)
                dp[u] = p[u] * (dp[u] - dot) * scale; /* now d(score) */
            for (u = 0; u <= t; u++) {
                axpy(dq, dp[u], a->k + (size_t)u * d + h * hd, hd);
                axpy(w->dk + (size_t)u * d + h * hd, dp[u], q, hd);
                axpy(w->dv + (size_t)u * d + h * hd, p[u], da, hd);
            }
        }
    }
}

static real sigmoid(real z)
{
    return 1 / (1 + rexp(-z));
}

/* Forward (and backward when w->backward) of one sequence: tokens s[0..T]. */
static void run_seq(struct work *w, const uint16_t *s, real loss_scale)
{
    int T = cfg.T, d = cfg.d, F = cfg.F, V = cfg.V, L = cfg.L, t, i, l;
    real *G = w->grad;
    const real *P = params;

    /* embeddings */
    for (t = 0; t < T; t++) {
        const real *e = P + lo.emb + (size_t)s[t] * d, *p = P + lo.pos + (size_t)t * d;
        real *x = w->la[0].x + (size_t)t * d;
        for (i = 0; i < d; i++)
            x[i] = e[i] + p[i];
    }
    for (l = 0; l < L; l++) {
        struct acts *a = &w->la[l];
        const struct layer_off *o = &lo.l[l];
        real *xnext = l + 1 < L ? w->la[l + 1].x : w->xf;
        size_t n;
        rmsnorm_fwd(a->n1, a->r1, a->x, P + o->g1, T, d);
        mm_fwd(a->q, a->n1, wt + o->wq, T, d, d);
        mm_fwd(a->k, a->n1, wt + o->wk, T, d, d);
        mm_fwd(a->v, a->n1, wt + o->wv, T, d, d);
        attention_fwd(a, T);
        mm_fwd(a->xm, a->a, wt + o->wo, T, d, d);
        for (n = 0; n < (size_t)T * d; n++)
            a->xm[n] += a->x[n];
        rmsnorm_fwd(a->n2, a->r2, a->xm, P + o->g2, T, d);
        mm_fwd(a->h1, a->n2, wt + o->w1, T, d, F);
        mm_fwd(a->h3, a->n2, wt + o->w3, T, d, F);
        for (n = 0; n < (size_t)T * F; n++) {
            a->sg[n] = sigmoid(a->h1[n]);
            a->g[n] = a->h1[n] * a->sg[n] * a->h3[n];
        }
        mm_fwd(xnext, a->g, wt + o->w2, T, F, d);
        for (n = 0; n < (size_t)T * d; n++)
            xnext[n] += a->xm[n];
    }
    rmsnorm_fwd(w->nf, w->rf, w->xf, P + lo.gf, T, d);
    mm_fwd(w->logits, w->nf, wt + lo.emb, T, d, V);
    for (t = 0; t < T; t++) {
        real *z = w->logits + (size_t)t * V, mx = z[0];
        double sum = 0;
        int tgt = s[t + 1];
        real zt;
        for (i = 1; i < V; i++)
            if (z[i] > mx)
                mx = z[i];
        zt = z[tgt] - mx;
        for (i = 0; i < V; i++) {
            z[i] = rexp(z[i] - mx);
            sum += z[i];
        }
        w->loss += -((double)zt - log(sum));
        if (w->backward) {
            real k = (real)(loss_scale / sum);
            for (i = 0; i < V; i++)
                z[i] *= k;
            z[tgt] -= loss_scale;
        }
    }
    if (!w->backward)
        return;

    /* backward */
    memset(w->dn, 0, sizeof(real) * (size_t)T * d);
    mm_bwd_x(w->dn, w->logits, P + lo.emb, T, d, V);
    mm_bwd_w(G + lo.emb, w->logits, w->nf, T, d, V);
    memset(w->dx, 0, sizeof(real) * (size_t)T * d);
    rmsnorm_bwd(w->dx, G + lo.gf, w->dn, w->xf, w->rf, P + lo.gf, T, d);
    for (l = L - 1; l >= 0; l--) {
        struct acts *a = &w->la[l];
        const struct layer_off *o = &lo.l[l];
        size_t n;
        /* x_next = xm + g W2^T */
        memcpy(w->dxm, w->dx, sizeof(real) * (size_t)T * d);
        memset(w->dg, 0, sizeof(real) * (size_t)T * F);
        mm_bwd_x(w->dg, w->dx, P + o->w2, T, F, d);
        mm_bwd_w(G + o->w2, w->dx, a->g, T, F, d);
        for (n = 0; n < (size_t)T * F; n++) {
            real z = a->h1[n], sg = a->sg[n];
            w->dh3[n] = w->dg[n] * z * sg;
            w->dh1[n] = w->dg[n] * a->h3[n] * sg * (1 + z * (1 - sg));
        }
        memset(w->dn, 0, sizeof(real) * (size_t)T * d);
        mm_bwd_x(w->dn, w->dh1, P + o->w1, T, d, F);
        mm_bwd_x(w->dn, w->dh3, P + o->w3, T, d, F);
        mm_bwd_w(G + o->w1, w->dh1, a->n2, T, d, F);
        mm_bwd_w(G + o->w3, w->dh3, a->n2, T, d, F);
        rmsnorm_bwd(w->dxm, G + o->g2, w->dn, a->xm, a->r2, P + o->g2, T, d);
        /* xm = x + a Wo^T */
        memcpy(w->dx, w->dxm, sizeof(real) * (size_t)T * d);
        memset(w->da, 0, sizeof(real) * (size_t)T * d);
        mm_bwd_x(w->da, w->dxm, P + o->wo, T, d, d);
        mm_bwd_w(G + o->wo, w->dxm, a->a, T, d, d);
        attention_bwd(w, a, T);
        memset(w->dn, 0, sizeof(real) * (size_t)T * d);
        mm_bwd_x(w->dn, w->dq, P + o->wq, T, d, d);
        mm_bwd_x(w->dn, w->dk, P + o->wk, T, d, d);
        mm_bwd_x(w->dn, w->dv, P + o->wv, T, d, d);
        mm_bwd_w(G + o->wq, w->dq, a->n1, T, d, d);
        mm_bwd_w(G + o->wk, w->dk, a->n1, T, d, d);
        mm_bwd_w(G + o->wv, w->dv, a->n1, T, d, d);
        rmsnorm_bwd(w->dx, G + o->g1, w->dn, a->x, a->r1, P + o->g1, T, d);
    }
    for (t = 0; t < T; t++) {
        real *ge = G + lo.emb + (size_t)s[t] * d, *gp = G + lo.pos + (size_t)t * d;
        const real *dx = w->dx + (size_t)t * d;
        for (i = 0; i < d; i++) {
            ge[i] += dx[i];
            gp[i] += dx[i];
        }
    }
}

/* ---------------------------------------------------------------- threads */

static struct work *works;
static real g_loss_scale;

static void *thread_main(void *arg)
{
    struct work *w = arg;
    int i;
    w->loss = 0;
    if (w->backward)
        memset(w->grad, 0, sizeof(real) * lo.total);
    for (i = 0; i < w->n_seqs; i++)
        run_seq(w, w->seqs[i], g_loss_scale);
    return NULL;
}

static void transpose_all(void)
{
    int l;
    size_t i, j;
    struct {
        size_t off;
        int rows, cols;
    } m[1 + 7 * 64];
    int nm = 0, k;
    m[nm].off = lo.emb; m[nm].rows = cfg.V; m[nm].cols = cfg.d; nm++;
    for (l = 0; l < cfg.L; l++) {
        const struct layer_off *o = &lo.l[l];
        m[nm].off = o->wq; m[nm].rows = cfg.d; m[nm].cols = cfg.d; nm++;
        m[nm].off = o->wk; m[nm].rows = cfg.d; m[nm].cols = cfg.d; nm++;
        m[nm].off = o->wv; m[nm].rows = cfg.d; m[nm].cols = cfg.d; nm++;
        m[nm].off = o->wo; m[nm].rows = cfg.d; m[nm].cols = cfg.d; nm++;
        m[nm].off = o->w1; m[nm].rows = cfg.F; m[nm].cols = cfg.d; nm++;
        m[nm].off = o->w3; m[nm].rows = cfg.F; m[nm].cols = cfg.d; nm++;
        m[nm].off = o->w2; m[nm].rows = cfg.d; m[nm].cols = cfg.F; nm++;
    }
    for (k = 0; k < nm; k++)
        for (i = 0; i < (size_t)m[k].rows; i++)
            for (j = 0; j < (size_t)m[k].cols; j++)
                wt[m[k].off + j * (size_t)m[k].rows + i] = params[m[k].off + i * (size_t)m[k].cols + j];
}

/* Mean loss over the sequences; gradients summed into works[0].grad when backward. */
static double run_batch(const uint16_t *const *seqs, int n, int backward)
{
    pthread_t th[64];
    int j, per = n / nthreads, extra = n % nthreads, at = 0;
    double loss = 0;
    transpose_all();
    g_loss_scale = (real)(1.0 / ((double)n * cfg.T));
    for (j = 0; j < nthreads; j++) {
        int k = per + (j < extra);
        works[j].seqs = seqs + at;
        works[j].n_seqs = k;
        works[j].backward = backward;
        at += k;
        if (j > 0 && pthread_create(&th[j], NULL, thread_main, &works[j]) != 0) {
            fprintf(stderr, "train: cannot start a thread\n");
            exit(1);
        }
    }
    thread_main(&works[0]);
    for (j = 1; j < nthreads; j++)
        pthread_join(th[j], NULL);
    for (j = 0; j < nthreads; j++)
        loss += works[j].loss;
    if (backward) {
        size_t i;
        for (j = 1; j < nthreads; j++)
            for (i = 0; i < lo.total; i++)
                works[0].grad[i] += works[j].grad[i];
    }
    return loss / ((double)n * cfg.T);
}

/* ---------------------------------------------------------------- init, optimiser */

static double gauss(uint64_t *state)
{
    double u1, u2;
    *state = splitmix(*state);
    u1 = ((double)(*state >> 11) + 0.5) / 9007199254740992.0;
    *state = splitmix(*state);
    u2 = ((double)(*state >> 11) + 0.5) / 9007199254740992.0;
    return sqrt(-2.0 * log(u1)) * cos(6.283185307179586 * u2);
}

static void init_params(uint64_t seed, double stdev)
{
    uint64_t st = seed ^ 0x1234567u;
    size_t i;
    int l;
    double res = stdev / sqrt(2.0 * cfg.L);
    for (i = 0; i < lo.total; i++)
        params[i] = (real)(gauss(&st) * stdev);
    for (l = 0; l < cfg.L; l++) {
        const struct layer_off *o = &lo.l[l];
        for (i = 0; i < (size_t)cfg.d; i++)
            params[o->g1 + i] = params[o->g2 + i] = 1;
        for (i = 0; i < (size_t)cfg.d * cfg.d; i++)
            params[o->wo + i] = (real)(params[o->wo + i] * (res / stdev));
        for (i = 0; i < (size_t)cfg.d * cfg.F; i++)
            params[o->w2 + i] = (real)(params[o->w2 + i] * (res / stdev));
    }
    for (i = 0; i < (size_t)cfg.d; i++)
        params[lo.gf + i] = 1;
}

/* 1 for parameters with weight decay (matrices and the token embedding) */
static unsigned char *decay;

static void init_decay(void)
{
    int l;
    decay = calloc(lo.total, 1);
    memset(decay + lo.emb, 1, (size_t)cfg.V * cfg.d);
    for (l = 0; l < cfg.L; l++) {
        const struct layer_off *o = &lo.l[l];
        memset(decay + o->wq, 1, 4 * (size_t)cfg.d * cfg.d);
        memset(decay + o->w1, 1, 3 * (size_t)cfg.d * cfg.F);
    }
}

static real *adam_m, *adam_v;

static double lr_at(const struct hyper *h, int step)
{
    double frac;
    if (step < h->warmup)
        return h->lr * (step + 1) / h->warmup;
    frac = (double)(step - h->warmup) / (double)(h->steps - h->warmup > 0 ? h->steps - h->warmup : 1);
    if (frac > 1)
        frac = 1;
    return h->lr * (h->min_lr_frac + (1 - h->min_lr_frac) * 0.5 * (1 + cos(3.141592653589793 * frac)));
}

static double adam_step(const struct hyper *h, int step)
{
    real *g = works[0].grad;
    double norm = 0, clip = 1, lr = lr_at(h, step);
    double bc1 = 1 - pow(h->beta1, step + 1), bc2 = 1 - pow(h->beta2, step + 1);
    size_t i;
    for (i = 0; i < lo.total; i++)
        norm += (double)g[i] * g[i];
    norm = sqrt(norm);
    if (h->clip > 0 && norm > h->clip)
        clip = h->clip / norm;
    for (i = 0; i < lo.total; i++) {
        double gi = g[i] * clip, m, v;
        m = adam_m[i] = (real)(h->beta1 * adam_m[i] + (1 - h->beta1) * gi);
        v = adam_v[i] = (real)(h->beta2 * adam_v[i] + (1 - h->beta2) * gi * gi);
        if (decay[i])
            params[i] = (real)(params[i] - lr * h->wd * params[i]);
        params[i] = (real)(params[i] - lr * (m / bc1) / (sqrt(v / bc2) + h->adam_eps));
    }
    return norm;
}

/* ---------------------------------------------------------------- checkpoint */

static int ckpt_write(const char *path, const struct hyper *h, int step)
{
    char tmp[4096];
    FILE *f;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    f = fopen(tmp, "wb");
    if (!f)
        return -1;
    fwrite("N2DCKPT1", 1, 8, f);
    put_u32(f, (uint32_t)sizeof(real));
    fwrite(&cfg, sizeof cfg, 1, f);
    fwrite(h, sizeof *h, 1, f);
    put_u32(f, (uint32_t)step);
    fwrite(params, sizeof(real), lo.total, f);
    fwrite(adam_m, sizeof(real), lo.total, f);
    fwrite(adam_v, sizeof(real), lo.total, f);
    if (fclose(f) != 0)
        return -1;
    return rename(tmp, path);
}

/* Returns the step, or -1 when there is no checkpoint (error exits). */
static int ckpt_read(const char *path, struct hyper *h)
{
    FILE *f = fopen(path, "rb");
    unsigned char m[12];
    int step;
    if (!f)
        return -1;
    if (fread(m, 1, 12, f) != 12 || memcmp(m, "N2DCKPT1", 8) != 0 || get_u32(m + 8) != sizeof(real) ||
        fread(&cfg, sizeof cfg, 1, f) != 1 || fread(h, sizeof *h, 1, f) != 1 || fread(m, 1, 4, f) != 4) {
        fprintf(stderr, "train: %s: not a checkpoint of this build\n", path);
        exit(1);
    }
    step = (int)get_u32(m);
    if (!config_valid(&cfg)) {
        fprintf(stderr, "train: %s: bad configuration\n", path);
        exit(1);
    }
    layout_init(&lo, &cfg);
    params = zalloc(lo.total);
    adam_m = zalloc(lo.total);
    adam_v = zalloc(lo.total);
    if (fread(params, sizeof(real), lo.total, f) != lo.total ||
        fread(adam_m, sizeof(real), lo.total, f) != lo.total ||
        fread(adam_v, sizeof(real), lo.total, f) != lo.total) {
        fprintf(stderr, "train: %s: truncated\n", path);
        exit(1);
    }
    fclose(f);
    return step;
}

/* ---------------------------------------------------------------- gradient check */

static int gradcheck(void)
{
    struct hyper h;
    uint16_t seqs[3][9];
    const uint16_t *sp[3];
    real *ga;
    double worst = 0;
    size_t i;
    int b, t, k, l;
    uint64_t st = 99;
    struct {
        const char *name;
        size_t off, n;
    } ts[32];
    int nts = 0;

    memset(&h, 0, sizeof h);
    cfg.V = 270; cfg.d = 12; cfg.L = 2; cfg.H = 3; cfg.F = 20; cfg.T = 8;
    layout_init(&lo, &cfg);
    params = zalloc(lo.total);
    wt = zalloc(lo.total);
    init_params(7, 0.3);
    for (i = 0; i < lo.total; i++) /* gains away from 1, so that their gradient matters */
        if (params[i] == 1)
            params[i] = (real)(1 + 0.3 * gauss(&st));
    nthreads = 2;
    works = calloc((size_t)nthreads, sizeof *works);
    for (k = 0; k < nthreads; k++)
        work_init(&works[k]);
    for (b = 0; b < 3; b++) {
        for (t = 0; t <= cfg.T; t++)
            seqs[b][t] = (uint16_t)(splitmix(st + (uint64_t)(b * 100 + t)) % (uint64_t)cfg.V);
        sp[b] = seqs[b];
    }
    run_batch(sp, 3, 1);
    ga = zalloc(lo.total);
    memcpy(ga, works[0].grad, sizeof(real) * lo.total);

    ts[nts].name = "emb"; ts[nts].off = lo.emb; ts[nts].n = (size_t)cfg.V * cfg.d; nts++;
    ts[nts].name = "pos"; ts[nts].off = lo.pos; ts[nts].n = (size_t)cfg.T * cfg.d; nts++;
    for (l = 0; l < cfg.L; l++) {
        const struct layer_off *o = &lo.l[l];
        size_t dd = (size_t)cfg.d * cfg.d, df = (size_t)cfg.d * cfg.F;
        ts[nts].name = "g1"; ts[nts].off = o->g1; ts[nts].n = (size_t)cfg.d; nts++;
        ts[nts].name = "wq"; ts[nts].off = o->wq; ts[nts].n = dd; nts++;
        ts[nts].name = "wk"; ts[nts].off = o->wk; ts[nts].n = dd; nts++;
        ts[nts].name = "wv"; ts[nts].off = o->wv; ts[nts].n = dd; nts++;
        ts[nts].name = "wo"; ts[nts].off = o->wo; ts[nts].n = dd; nts++;
        ts[nts].name = "g2"; ts[nts].off = o->g2; ts[nts].n = (size_t)cfg.d; nts++;
        ts[nts].name = "w1"; ts[nts].off = o->w1; ts[nts].n = df; nts++;
        ts[nts].name = "w3"; ts[nts].off = o->w3; ts[nts].n = df; nts++;
        ts[nts].name = "w2"; ts[nts].off = o->w2; ts[nts].n = df; nts++;
    }
    ts[nts].name = "gf"; ts[nts].off = lo.gf; ts[nts].n = (size_t)cfg.d; nts++;

    for (k = 0; k < nts; k++) {
        double tworst = 0;
        int j;
        for (j = 0; j < 6; j++) {
            size_t idx = ts[k].off + splitmix((uint64_t)(k * 31 + j)) % ts[k].n;
            real save = params[idx];
            double eps = 1e-5, lp, lm, num, an = ga[idx], err;
            if (ts[k].off == lo.emb) /* a row that occurs in the batch */
                idx = lo.emb + (size_t)seqs[j % 3][j % cfg.T] * cfg.d + (size_t)j % cfg.d;
            save = params[idx];
            an = ga[idx];
            params[idx] = (real)(save + eps);
            lp = run_batch(sp, 3, 0);
            params[idx] = (real)(save - eps);
            lm = run_batch(sp, 3, 0);
            params[idx] = save;
            num = (lp - lm) / (2 * eps);
            err = fabs(num - an) / (fabs(num) + fabs(an) + 1e-7);
            if (err > tworst)
                tworst = err;
        }
        printf("gradcheck %-3s layer-slot %2d: max relative error %.2e\n", ts[k].name, k, tworst);
        if (tworst > worst)
            worst = tworst;
    }
    printf("gradcheck: worst relative error %.2e (limit 1e-6) %s\n", worst, worst < 1e-6 ? "ok" : "FAIL");
    (void)h;
    return worst < 1e-6 ? 0 : 1;
}

/* ---------------------------------------------------------------- PyTorch fixture */

/* tools/llm/train_torch.py --fixture writes a model, a batch, and the loss and the
 * gradient PyTorch computes for them (float64). Here the same batch goes through
 * this trainer's forward and backward pass; the two must agree, which shows that
 * the PyTorch script trains exactly the model defined here. File: "N2DFIX01",
 * u32 V d L H F T B, f64 params[P] (layout of model.h), u16 tokens[B][T+1],
 * f64 loss, f64 grad[P], little-endian. */
static double rd_f64(const unsigned char *p)
{
    uint64_t u = 0;
    double v;
    int i;
    for (i = 7; i >= 0; i--)
        u = u << 8 | p[i];
    memcpy(&v, &u, 8);
    return v;
}

static int fixture(const char *path)
{
    size_t n, i, need, off;
    unsigned char *buf = (unsigned char *)read_file(path, &n);
    int B, b, t;
    uint16_t *tok;
    const uint16_t **sp;
    double loss, want, gmax = 0, emax = 0, tol = sizeof(real) == sizeof(double) ? 1e-9 : 2e-4;
    if (!buf || n < 36 || memcmp(buf, "N2DFIX01", 8) != 0) {
        fprintf(stderr, "train: %s: not a fixture\n", path);
        return 2;
    }
    cfg.V = (int)get_u32(buf + 8); cfg.d = (int)get_u32(buf + 12); cfg.L = (int)get_u32(buf + 16);
    cfg.H = (int)get_u32(buf + 20); cfg.F = (int)get_u32(buf + 24); cfg.T = (int)get_u32(buf + 28);
    B = (int)get_u32(buf + 32);
    if (!config_valid(&cfg) || B <= 0)
        return 2;
    layout_init(&lo, &cfg);
    need = 36 + 8 * lo.total + 2 * (size_t)B * (cfg.T + 1) + 8 + 8 * lo.total;
    if (n != need) {
        fprintf(stderr, "train: %s: size %zu, expected %zu\n", path, n, need);
        return 2;
    }
    params = zalloc(lo.total);
    wt = zalloc(lo.total);
    for (i = 0; i < lo.total; i++)
        params[i] = (real)rd_f64(buf + 36 + 8 * i);
    off = 36 + 8 * lo.total;
    tok = malloc(sizeof(uint16_t) * (size_t)B * (cfg.T + 1));
    sp = malloc(sizeof *sp * (size_t)B);
    for (b = 0; b < B; b++) {
        for (t = 0; t <= cfg.T; t++) {
            size_t k = (size_t)b * (cfg.T + 1) + t;
            tok[k] = (uint16_t)(buf[off + 2 * k] | buf[off + 2 * k + 1] << 8);
        }
        sp[b] = tok + (size_t)b * (cfg.T + 1);
    }
    off += 2 * (size_t)B * (cfg.T + 1);
    want = rd_f64(buf + off);
    off += 8;
    works = calloc((size_t)nthreads, sizeof *works);
    for (b = 0; b < nthreads; b++)
        work_init(&works[b]);
    loss = run_batch(sp, B, 1);
    for (i = 0; i < lo.total; i++) {
        double g = rd_f64(buf + off + 8 * i);
        if (fabs(g) > gmax)
            gmax = fabs(g);
    }
    for (i = 0; i < lo.total; i++) {
        double e = fabs((double)works[0].grad[i] - rd_f64(buf + off + 8 * i)) / gmax;
        if (e > emax)
            emax = e;
    }
    printf("fixture: %zu parameters, %d sequences; loss PyTorch %.12f here %.12f (relative difference "
           "%.1e); gradient max difference / max |gradient| %.1e (limit %.0e) %s\n",
           lo.total, B, want, loss, fabs(loss - want) / fabs(want), emax, tol,
           fabs(loss - want) / fabs(want) < tol && emax < tol ? "ok" : "FAIL");
    return fabs(loss - want) / fabs(want) < tol && emax < tol ? 0 : 1;
}

/* ---------------------------------------------------------------- main */

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec * 1e-9;
}

static void make_batch(const struct data *dt, uint64_t seed, int step, int B, const uint16_t **out)
{
    int b;
    for (b = 0; b < B; b++) {
        uint64_t r = splitmix(seed * 0x100000001B3u ^ ((uint64_t)step << 20) ^ (uint64_t)b);
        out[b] = dt->tok + dt->starts[r % dt->n_starts];
    }
}

static double evaluate(const struct data *dv, int n)
{
    const uint16_t **seqs = malloc(sizeof *seqs * (size_t)n);
    double loss = 0;
    int b, done = 0;
    for (b = 0; b < n; b++)
        seqs[b] = dv->tok + dv->starts[(size_t)b * dv->n_starts / (size_t)n];
    while (done < n) {
        int k = n - done < 8 * nthreads ? n - done : 8 * nthreads;
        loss += run_batch(seqs + done, k, 0) * k;
        done += k;
    }
    free(seqs);
    return loss / n;
}

int main(int argc, char **argv)
{
    const char *ckpt = NULL, *train_path = NULL, *valid_path = NULL, *export_path = NULL, *vocab = NULL;
    struct hyper h;
    struct config want = {2048, 128, 6, 4, 384, 256};
    double budget = 0, save_every = 600, t0 = now(), last_save, step_time = 0;
    int eval_every = 200, eval_seqs = 64, step, i;
    struct data dt, dv;
    const uint16_t **batch;

    memset(&h, 0, sizeof h);
    h.B = 32; h.steps = 10000; h.warmup = 200; h.lr = 1e-3; h.wd = 0.1;
    h.beta1 = 0.9; h.beta2 = 0.95; h.adam_eps = 1e-8; h.clip = 1.0; h.min_lr_frac = 0.1; h.seed = 1;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (strcmp(a, "-gradcheck") == 0)
            return gradcheck();
        if (strcmp(a, "-fixture") == 0 && v)
            return fixture(v);
#define OPT(name, stmt) else if (strcmp(a, name) == 0 && v) { stmt; i++; }
        if (0) {}
        OPT("-ckpt", ckpt = v) OPT("-data", train_path = v) OPT("-valid", valid_path = v)
        OPT("-export", export_path = v) OPT("-vocab", vocab = v)
        OPT("-V", want.V = atoi(v)) OPT("-d", want.d = atoi(v)) OPT("-L", want.L = atoi(v))
        OPT("-H", want.H = atoi(v)) OPT("-F", want.F = atoi(v)) OPT("-T", want.T = atoi(v))
        OPT("-B", h.B = atoi(v)) OPT("-steps", h.steps = atoi(v)) OPT("-warmup", h.warmup = atoi(v))
        OPT("-lr", h.lr = atof(v)) OPT("-wd", h.wd = atof(v)) OPT("-seed", h.seed = strtoull(v, NULL, 10))
        OPT("-threads", nthreads = atoi(v)) OPT("-time", budget = atof(v))
        OPT("-eval-every", eval_every = atoi(v)) OPT("-eval-seqs", eval_seqs = atoi(v))
        OPT("-save-every", save_every = atof(v))
        else {
            fprintf(stderr, "train: bad option %s (see the comment at the top of tools/llm/train.c)\n", a);
            return 2;
        }
#undef OPT
    }
    if (!ckpt || nthreads < 1 || nthreads > 64) {
        fprintf(stderr, "train: -ckpt is required\n");
        return 2;
    }

    if (export_path) {
        uint16_t *pairs;
        float *fp;
        size_t n;
        char *buf;
        int nm;
        if (!vocab || ckpt_read(ckpt, &h) < 0) {
            fprintf(stderr, "train: -export needs -vocab and an existing checkpoint\n");
            return 2;
        }
        buf = read_file(vocab, &n);
        if (!buf || n < 12 || memcmp(buf, "N2DBPE01", 8) != 0 ||
            (nm = (int)get_u32((unsigned char *)buf + 8)) != cfg.V - 257 || n != 12 + 4 * (size_t)nm) {
            fprintf(stderr, "train: %s does not match the model's vocabulary size\n", vocab);
            return 1;
        }
        pairs = malloc(sizeof(uint16_t) * 2 * (size_t)nm + 2);
        for (i = 0; i < 2 * nm; i++)
            pairs[i] = (uint16_t)((unsigned char)buf[12 + 2 * i] | (unsigned char)buf[13 + 2 * i] << 8);
        fp = malloc(sizeof(float) * lo.total);
        for (n = 0; n < lo.total; n++)
            fp[n] = (float)params[n];
        if (model_write_f16(export_path, &cfg, nm, pairs, fp) != 0) {
            fprintf(stderr, "train: cannot write %s\n", export_path);
            return 1;
        }
        return 0;
    }

    step = ckpt_read(ckpt, &h);
    if (step < 0) {
        cfg = want;
        if (!config_valid(&cfg)) {
            fprintf(stderr, "train: bad configuration\n");
            return 2;
        }
        layout_init(&lo, &cfg);
        params = zalloc(lo.total);
        adam_m = zalloc(lo.total);
        adam_v = zalloc(lo.total);
        init_params(h.seed, 0.02);
        step = 0;
        fprintf(stderr, "train: new model V=%d d=%d L=%d H=%d F=%d T=%d, %zu parameters\n", cfg.V, cfg.d,
                cfg.L, cfg.H, cfg.F, cfg.T, lo.total);
    } else {
        fprintf(stderr, "train: resuming at step %d of %d (%zu parameters)\n", step, h.steps, lo.total);
    }
    if (!train_path || data_load(train_path, cfg.T, cfg.V, &dt) != 0) {
        fprintf(stderr, "train: cannot read the training tokens (-data)\n");
        return 1;
    }
    if (valid_path && data_load(valid_path, cfg.T, cfg.V, &dv) != 0) {
        fprintf(stderr, "train: cannot read %s\n", valid_path);
        return 1;
    }
    wt = zalloc(lo.total);
    init_decay();
    works = calloc((size_t)nthreads, sizeof *works);
    for (i = 0; i < nthreads; i++)
        work_init(&works[i]);
    batch = malloc(sizeof *batch * (size_t)h.B);
    last_save = now();

    while (step < h.steps) {
        double ts = now(), loss, norm;
        /* every run makes progress: the budget is looked at after the first step */
        if (budget > 0 && step_time > 0 && ts - t0 + 1.5 * step_time + 5 > budget) {
            if (ckpt_write(ckpt, &h, step) != 0)
                return 1;
            fprintf(stderr, "train: paused at step %d of %d (time budget); run again to continue\n", step,
                    h.steps);
            return 3;
        }
        make_batch(&dt, h.seed, step, h.B, batch);
        loss = run_batch(batch, h.B, 1);
        norm = adam_step(&h, step);
        step++;
        step_time = now() - ts;
        if (step % 10 == 0 || step == 1)
            fprintf(stderr, "step %6d  loss %.4f  |g| %.3f  lr %.2e  %.2fs/step  %.0f tok/s\n", step, loss,
                    norm, lr_at(&h, step - 1), step_time, h.B * cfg.T / step_time);
        if (valid_path && (step % eval_every == 0 || step == h.steps))
            fprintf(stderr, "eval  %6d  held-out loss %.4f\n", step, evaluate(&dv, eval_seqs));
        if (now() - last_save > save_every) {
            if (ckpt_write(ckpt, &h, step) != 0)
                return 1;
            last_save = now();
        }
    }
    if (ckpt_write(ckpt, &h, step) != 0)
        return 1;
    fprintf(stderr, "train: done, step %d\n", step);
    return 0;
}
