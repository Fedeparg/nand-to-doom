/* Quantiser (docs/LLM.md §5): float model file (*.f16) -> integer model (*.q8).
 *
 *   quant model.f16 model.q8
 *
 * Every matrix row gets a symmetric int8 code with scale s = max|w| / 127, written
 * as a 15-bit mantissa and a power of two. RMSNorm gains are folded into the
 * matrices that read the normalised vector (g1 into wq wk wv, g2 into w1 w3, gf
 * into the output matrix, which is otherwise the token embedding), and the
 * attention's 1/sqrt(head size) into wq. The exp and sigmoid tables are computed
 * here in double precision and stored in the file, so the machine never needs
 * floating point. Deterministic: same input, same bytes. */
#include "model.h"

#include <math.h>

#define LM_EXP_N 1024
#define LM_SIG_N 1024

static void put_i32(FILE *f, int32_t v)
{
    put_u32(f, (uint32_t)v);
}

static void pad4(FILE *f, size_t n)
{
    while (n++ % 4)
        fputc(0, f);
}

/* W[rows][cols] * diag(colscale) * rowscale, quantised */
static void put_matrix(FILE *f, const float *w, int rows, int cols, const float *colscale, double rowscale)
{
    int r, c;
    double *row = malloc(sizeof(double) * (size_t)cols);
    int32_t *sm = malloc(sizeof(int32_t) * (size_t)rows);
    int8_t *se = malloc((size_t)rows);
    signed char *q = malloc((size_t)rows * (size_t)cols);
    for (r = 0; r < rows; r++) {
        double mx = 0, s, mant;
        int e;
        for (c = 0; c < cols; c++) {
            row[c] = (double)w[(size_t)r * cols + c] * (colscale ? colscale[c] : 1.0) * rowscale;
            if (fabs(row[c]) > mx)
                mx = fabs(row[c]);
        }
        if (mx == 0)
            mx = 1e-30;
        s = mx / 127.0;
        mant = frexp(s, &e); /* s = mant * 2^e, mant in [0.5, 1) */
        sm[r] = (int32_t)floor(mant * 32768.0 + 0.5);
        e -= 15;
        if (sm[r] == 32768) {
            sm[r] = 16384;
            e++;
        }
        if (e < -62)
            e = -62, sm[r] = 0;
        se[r] = (int8_t)e;
        s = sm[r] * ldexp(1.0, e); /* the scale the machine will use */
        for (c = 0; c < cols; c++) {
            long v = s > 0 ? lround(row[c] / s) : 0;
            if (v > 127)
                v = 127;
            if (v < -127)
                v = -127;
            q[(size_t)r * cols + c] = (signed char)v;
        }
    }
    for (r = 0; r < rows; r++)
        put_i32(f, sm[r]);
    for (r = 0; r < rows; r++)
        fputc((unsigned char)se[r], f);
    pad4(f, (size_t)rows);
    fwrite(q, 1, (size_t)rows * cols, f);
    pad4(f, (size_t)rows * cols);
    free(row);
    free(sm);
    free(se);
    free(q);
}

int main(int argc, char **argv)
{
    struct config c;
    struct layout lo;
    uint16_t *pairs;
    float *p;
    int nm, i, l;
    FILE *f;
    char tmp[4096];
    double qscale;

    if (argc != 3) {
        fprintf(stderr, "usage: quant model.f16 model.q8\n");
        return 2;
    }
    if (model_read_f16(argv[1], &c, &nm, &pairs, &p) != 0) {
        fprintf(stderr, "quant: %s: not a float model\n", argv[1]);
        return 1;
    }
    layout_init(&lo, &c);
    snprintf(tmp, sizeof tmp, "%s.tmp", argv[2]);
    f = fopen(tmp, "wb");
    if (!f) {
        fprintf(stderr, "quant: cannot write %s\n", argv[2]);
        return 1;
    }
    fwrite("N2DLMQ8", 1, 8, f);
    put_u32(f, 1);
    put_u32(f, (uint32_t)c.V); put_u32(f, (uint32_t)c.d); put_u32(f, (uint32_t)c.L);
    put_u32(f, (uint32_t)c.H); put_u32(f, (uint32_t)c.F); put_u32(f, (uint32_t)c.T);
    put_u32(f, (uint32_t)nm);
    for (i = 0; i < 2 * nm; i++) {
        fputc(pairs[i] & 0xff, f);
        fputc(pairs[i] >> 8, f);
    }
    pad4(f, 4 * (size_t)nm);
    for (i = 0; i <= LM_EXP_N; i++)
        put_i32(f, (int32_t)floor(1048576.0 * exp(-i / 64.0) + 0.5));
    for (i = 0; i <= LM_SIG_N; i++)
        put_i32(f, (int32_t)floor(65536.0 / (1.0 + exp(-(-16.0 + i / 32.0))) + 0.5));
    put_matrix(f, p + lo.emb, c.V, c.d, NULL, 1.0);
    put_matrix(f, p + lo.pos, c.T, c.d, NULL, 1.0);
    qscale = 1.0 / sqrt((double)(c.d / c.H));
    for (l = 0; l < c.L; l++) {
        const struct layer_off *o = &lo.l[l];
        put_matrix(f, p + o->wq, c.d, c.d, p + o->g1, qscale);
        put_matrix(f, p + o->wk, c.d, c.d, p + o->g1, 1.0);
        put_matrix(f, p + o->wv, c.d, c.d, p + o->g1, 1.0);
        put_matrix(f, p + o->wo, c.d, c.d, NULL, 1.0);
        put_matrix(f, p + o->w1, c.F, c.d, p + o->g2, 1.0);
        put_matrix(f, p + o->w3, c.F, c.d, p + o->g2, 1.0);
        put_matrix(f, p + o->w2, c.d, c.F, NULL, 1.0);
    }
    put_matrix(f, p + lo.emb, c.V, c.d, p + lo.gf, 1.0);
    if (fclose(f) != 0 || rename(tmp, argv[2]) != 0) {
        fprintf(stderr, "quant: cannot write %s\n", argv[2]);
        return 1;
    }
    return 0;
}
