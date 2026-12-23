/* Host tools of the language model: the architecture's parameter layout and
 * the float model file (docs/LLM.md §2, §5).
 *
 * A decoder-only transformer: token + learned position embeddings; L blocks of
 * pre-norm causal multi-head attention and a SwiGLU feed-forward, each with an
 * RMSNorm (gain, no bias) and a residual connection; a final RMSNorm; output
 * logits through the token embedding (tied). No biases anywhere.
 *
 * Parameters, in this order (matrices W[out][in], row-major):
 *   emb[V][d]  pos[T][d]
 *   per layer: g1[d] wq[d][d] wk[d][d] wv[d][d] wo[d][d] g2[d] w1[F][d] w3[F][d] w2[d][F]
 *   gf[d]
 * The float model file ("*.f16"): "N2DLMF16", u32 V d L H F T n_merges, the merges
 * (u16 a, u16 b), then every parameter as an IEEE binary16, all little-endian. */
#ifndef LLM_MODEL_H
#define LLM_MODEL_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct config {
    int V, d, L, H, F, T;
};

struct layer_off {
    size_t g1, wq, wk, wv, wo, g2, w1, w3, w2;
};

struct layout {
    size_t emb, pos, gf, total;
    struct layer_off *l;
};

static inline void layout_init(struct layout *lo, const struct config *c)
{
    size_t p = 0, d = (size_t)c->d, F = (size_t)c->F;
    int i;
    lo->l = malloc(sizeof *lo->l * (size_t)c->L);
    lo->emb = p; p += (size_t)c->V * d;
    lo->pos = p; p += (size_t)c->T * d;
    for (i = 0; i < c->L; i++) {
        struct layer_off *o = &lo->l[i];
        o->g1 = p; p += d;
        o->wq = p; p += d * d;
        o->wk = p; p += d * d;
        o->wv = p; p += d * d;
        o->wo = p; p += d * d;
        o->g2 = p; p += d;
        o->w1 = p; p += F * d;
        o->w3 = p; p += F * d;
        o->w2 = p; p += d * F;
    }
    lo->gf = p; p += d;
    lo->total = p;
}

static inline int config_valid(const struct config *c)
{
    return c->V > 256 && c->V < 65536 && c->d > 0 && c->d <= 1024 && c->L > 0 && c->L <= 64 &&
           c->H > 0 && c->d % c->H == 0 && c->F > 0 && c->F <= 4096 && c->T > 1 && c->T <= 4096;
}

/* IEEE binary16 <-> binary32, round to nearest even */
static inline uint16_t f32_to_f16(float f)
{
    uint32_t x, sign, mant;
    int exp;
    memcpy(&x, &f, 4);
    sign = (x >> 16) & 0x8000u;
    exp = (int)((x >> 23) & 0xff) - 127 + 15;
    mant = x & 0x7fffffu;
    if (((x >> 23) & 0xff) == 0xff)
        return (uint16_t)(sign | 0x7c00u | (mant ? 0x200u : 0));
    if (exp >= 31)
        return (uint16_t)(sign | 0x7c00u);
    if (exp <= 0) {
        uint32_t m, half, rem;
        int shift;
        if (exp < -10)
            return (uint16_t)sign;
        m = mant | 0x800000u;
        shift = 14 - exp;
        half = 1u << (shift - 1);
        rem = m & ((1u << shift) - 1);
        m >>= shift;
        if (rem > half || (rem == half && (m & 1)))
            m++;
        return (uint16_t)(sign | m);
    } else {
        uint32_t m = mant >> 13, rem = mant & 0x1fffu, h;
        h = ((uint32_t)exp << 10) | m;
        if (rem > 0x1000u || (rem == 0x1000u && (m & 1)))
            h++; /* may carry into the exponent: still correct, up to infinity */
        return (uint16_t)(sign | h);
    }
}

static inline float f16_to_f32(uint16_t h)
{
    uint32_t sign = (uint32_t)(h & 0x8000u) << 16, exp = (h >> 10) & 0x1f, mant = h & 0x3ffu, x;
    float f;
    if (exp == 0) {
        if (mant == 0) {
            x = sign;
        } else {
            exp = 127 - 15 + 1;
            while (!(mant & 0x400u)) {
                mant <<= 1;
                exp--;
            }
            x = sign | (exp << 23) | ((mant & 0x3ffu) << 13);
        }
    } else if (exp == 31) {
        x = sign | 0x7f800000u | (mant << 13);
    } else {
        x = sign | ((exp - 15 + 127) << 23) | (mant << 13);
    }
    memcpy(&f, &x, 4);
    return f;
}

static inline void put_u32(FILE *f, uint32_t v)
{
    fputc((int)(v & 0xff), f);
    fputc((int)((v >> 8) & 0xff), f);
    fputc((int)((v >> 16) & 0xff), f);
    fputc((int)(v >> 24), f);
}

static inline uint32_t get_u32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Whole file into a malloc'd buffer (NUL-terminated); NULL on error. */
static inline char *read_file(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    char *buf;
    long size;
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buf = malloc((size_t)size + 1);
    if (buf && fread(buf, 1, (size_t)size, f) != (size_t)size) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    if (buf) {
        buf[size] = 0;
        *n = (size_t)size;
    }
    return buf;
}

/* Write the float model file; params as float. Returns 0 on success. */
static inline int model_write_f16(const char *path, const struct config *c, int n_merges,
                                  const uint16_t *pairs, const float *params)
{
    struct layout lo;
    char tmp[4096];
    FILE *f;
    size_t i;
    layout_init(&lo, c);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    f = fopen(tmp, "wb");
    if (!f)
        return -1;
    fwrite("N2DLMF16", 1, 8, f);
    put_u32(f, (uint32_t)c->V); put_u32(f, (uint32_t)c->d); put_u32(f, (uint32_t)c->L);
    put_u32(f, (uint32_t)c->H); put_u32(f, (uint32_t)c->F); put_u32(f, (uint32_t)c->T);
    put_u32(f, (uint32_t)n_merges);
    for (i = 0; i < 2 * (size_t)n_merges; i++) {
        fputc(pairs[i] & 0xff, f);
        fputc(pairs[i] >> 8, f);
    }
    for (i = 0; i < lo.total; i++) {
        uint16_t h = f32_to_f16(params[i]);
        fputc(h & 0xff, f);
        fputc(h >> 8, f);
    }
    free(lo.l);
    if (fclose(f) != 0)
        return -1;
    return rename(tmp, path);
}

/* Read the float model file. Allocates *pairs and *params. Returns 0 on success. */
static inline int model_read_f16(const char *path, struct config *c, int *n_merges, uint16_t **pairs,
                                 float **params)
{
    FILE *f = fopen(path, "rb");
    unsigned char hdr[36], *buf;
    struct layout lo;
    long size;
    size_t i, need;
    if (!f)
        return -1;
    if (fread(hdr, 1, 36, f) != 36 || memcmp(hdr, "N2DLMF16", 8) != 0) {
        fclose(f);
        return -1;
    }
    c->V = (int)get_u32(hdr + 8); c->d = (int)get_u32(hdr + 12); c->L = (int)get_u32(hdr + 16);
    c->H = (int)get_u32(hdr + 20); c->F = (int)get_u32(hdr + 24); c->T = (int)get_u32(hdr + 28);
    *n_merges = (int)get_u32(hdr + 32);
    if (!config_valid(c) || *n_merges != c->V - 257) {
        fclose(f);
        return -1;
    }
    layout_init(&lo, c);
    need = 4 * (size_t)*n_merges + 2 * lo.total;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 36, SEEK_SET);
    if (size < 0 || (size_t)size != 36 + need) {
        fclose(f);
        free(lo.l);
        return -1;
    }
    buf = malloc(need);
    *pairs = malloc(sizeof(uint16_t) * 2 * (size_t)*n_merges + 2);
    *params = malloc(sizeof(float) * lo.total);
    if (!buf || !*pairs || !*params || fread(buf, 1, need, f) != need) {
        fclose(f);
        return -1;
    }
    fclose(f);
    for (i = 0; i < 2 * (size_t)*n_merges; i++)
        (*pairs)[i] = (uint16_t)(buf[2 * i] | buf[2 * i + 1] << 8);
    for (i = 0; i < lo.total; i++) {
        const unsigned char *p = buf + 4 * (size_t)*n_merges + 2 * i;
        (*params)[i] = f16_to_f32((uint16_t)(p[0] | p[1] << 8));
    }
    free(buf);
    free(lo.l);
    return 0;
}

#endif
