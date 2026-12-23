/* Byte-level BPE tokenizer: see tok.h. */
#include "tok.h"

#include <stdlib.h>
#include <string.h>

static int cls(int c)
{
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
        return 1;
    if (c >= '0' && c <= '9')
        return 2;
    if (c >= 0x80)
        return 3;
    return 0;
}

int tok_word_len(const uint8_t *s, int n)
{
    int i = 0, c;
    if (n <= 0)
        return 0;
    if (s[0] == '\n')
        return 1;
    if (s[0] == ' ') {
        if (n == 1 || s[1] == ' ' || s[1] == '\n')
            return 1;
        i = 1;
    }
    c = cls(s[i]);
    i++;
    if (c != 0)
        while (i < n && i < TOK_MAX_WORD && cls(s[i]) == c)
            i++;
    return i;
}

static uint32_t hash_pair(uint32_t key)
{
    key *= 2654435761u;
    return key ^ (key >> 15);
}

int tok_rank(const struct tok *t, int a, int b)
{
    int32_t key = (int32_t)(((uint32_t)a << 16) | (uint32_t)b) + 1;
    uint32_t h = hash_pair((uint32_t)key);
    for (;;) {
        int32_t k = t->hkey[h & (uint32_t)t->hmask];
        if (k == key)
            return t->hval[h & (uint32_t)t->hmask];
        if (k == 0)
            return -1;
        h++;
    }
}

void tok_free(struct tok *t)
{
    free(t->merge_a);
    free(t->merge_b);
    free(t->hkey);
    free(t->hval);
    free(t->str_off);
    free(t->str_len);
    free(t->str);
    memset(t, 0, sizeof *t);
}

int tok_init(struct tok *t, int n_merges, const uint16_t *pairs)
{
    int i, size = 16, nv = TOK_FIRST_MERGE + n_merges;
    uint32_t total = 0;

    memset(t, 0, sizeof *t);
    if (n_merges < 0 || nv > 65535)
        return -1;
    while (size < 2 * n_merges + 2)
        size *= 2;
    t->n_merges = n_merges;
    t->n_vocab = nv;
    t->hmask = size - 1;
    t->merge_a = malloc(sizeof(uint16_t) * (size_t)(n_merges + 1));
    t->merge_b = malloc(sizeof(uint16_t) * (size_t)(n_merges + 1));
    t->hkey = calloc((size_t)size, sizeof(int32_t));
    t->hval = calloc((size_t)size, sizeof(int32_t));
    t->str_off = malloc(sizeof(uint32_t) * (size_t)nv);
    t->str_len = malloc(sizeof(uint16_t) * (size_t)nv);
    if (!t->merge_a || !t->merge_b || !t->hkey || !t->hval || !t->str_off || !t->str_len)
        goto fail;
    for (i = 0; i < 256; i++)
        t->str_len[i] = 1;
    t->str_len[TOK_EOT] = 0;
    for (i = 0; i < n_merges; i++) {
        int a = pairs[2 * i], b = pairs[2 * i + 1], id = TOK_FIRST_MERGE + i;
        int32_t key;
        uint32_t h;
        if (a >= id || b >= id || a == TOK_EOT || b == TOK_EOT)
            goto fail;
        if (t->str_len[a] + t->str_len[b] > TOK_MAX_WORD)
            goto fail;
        t->merge_a[i] = (uint16_t)a;
        t->merge_b[i] = (uint16_t)b;
        t->str_len[id] = (uint16_t)(t->str_len[a] + t->str_len[b]);
        key = (int32_t)(((uint32_t)a << 16) | (uint32_t)b) + 1;
        h = hash_pair((uint32_t)key);
        while (t->hkey[h & (uint32_t)t->hmask] != 0) {
            if (t->hkey[h & (uint32_t)t->hmask] == key)
                goto fail; /* duplicate merge */
            h++;
        }
        t->hkey[h & (uint32_t)t->hmask] = key;
        t->hval[h & (uint32_t)t->hmask] = i;
    }
    for (i = 0; i < nv; i++) {
        t->str_off[i] = total;
        total += t->str_len[i];
    }
    t->str = malloc(total + 1);
    if (!t->str)
        goto fail;
    for (i = 0; i < 256; i++)
        t->str[t->str_off[i]] = (uint8_t)i;
    for (i = 0; i < n_merges; i++) {
        int a = t->merge_a[i], b = t->merge_b[i], id = TOK_FIRST_MERGE + i;
        memcpy(t->str + t->str_off[id], t->str + t->str_off[a], t->str_len[a]);
        memcpy(t->str + t->str_off[id] + t->str_len[a], t->str + t->str_off[b], t->str_len[b]);
    }
    return 0;
fail:
    tok_free(t);
    return -1;
}

int tok_encode_word(const struct tok *t, const uint8_t *w, int n, uint16_t *out)
{
    int i, len = n;
    for (i = 0; i < n; i++)
        out[i] = w[i];
    for (;;) {
        int best = -1, at = -1;
        for (i = 0; i + 1 < len; i++) {
            int r = tok_rank(t, out[i], out[i + 1]);
            if (r >= 0 && (best < 0 || r < best)) {
                best = r;
                at = i;
            }
        }
        if (best < 0)
            return len;
        out[at] = (uint16_t)(TOK_FIRST_MERGE + best);
        for (i = at + 1; i + 1 < len; i++)
            out[i] = out[i + 1];
        len--;
    }
}

int tok_encode(const struct tok *t, const uint8_t *s, int n, uint16_t *out, int max)
{
    uint16_t buf[TOK_MAX_WORD];
    int pos = 0, count = 0;
    while (pos < n) {
        int wl = tok_word_len(s + pos, n - pos), k, i;
        k = tok_encode_word(t, s + pos, wl, buf);
        for (i = 0; i < k; i++) {
            if (count < max)
                out[count] = buf[i];
            count++;
        }
        pos += wl;
    }
    return count;
}

const uint8_t *tok_str(const struct tok *t, int id, int *len)
{
    if (id < 0 || id >= t->n_vocab) {
        *len = 0;
        return t->str;
    }
    *len = t->str_len[id];
    return t->str + t->str_off[id];
}
