/* Random numbers: a ChaCha20 block function (RFC 8439) in counter mode, rekeyed
 * from its own output after every request and stirred with interrupt times. On
 * our machine in deterministic mode everything here is reproducible by design. */
#include "kernel.h"

static u32 key[8];
static u32 pool[8];
static u32 pool_at;

static u32 rotl(u32 v, int n) { return (v << n) | (v >> (32 - n)); }

static void quarter(u32 *s, int a, int b, int c, int d)
{
    s[a] += s[b]; s[d] = rotl(s[d] ^ s[a], 16);
    s[c] += s[d]; s[b] = rotl(s[b] ^ s[c], 12);
    s[a] += s[b]; s[d] = rotl(s[d] ^ s[a], 8);
    s[c] += s[d]; s[b] = rotl(s[b] ^ s[c], 7);
}

static void block(u32 counter, u32 out[16])
{
    static const u32 sigma[4] = { 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574 };
    u32 in[16];
    int i;

    for (i = 0; i < 4; i++) in[i] = sigma[i];
    for (i = 0; i < 8; i++) in[4 + i] = key[i];
    in[12] = counter;
    in[13] = in[14] = in[15] = 0;
    memcpy(out, in, sizeof in);
    for (i = 0; i < 10; i++) {
        quarter(out, 0, 4, 8, 12);
        quarter(out, 1, 5, 9, 13);
        quarter(out, 2, 6, 10, 14);
        quarter(out, 3, 7, 11, 15);
        quarter(out, 0, 5, 10, 15);
        quarter(out, 1, 6, 11, 12);
        quarter(out, 2, 7, 8, 13);
        quarter(out, 3, 4, 9, 14);
    }
    for (i = 0; i < 16; i++) out[i] += in[i];
}

void random_stir(u32 v)
{
    pool[pool_at] = rotl(pool[pool_at], 7) ^ v;
    pool_at = (pool_at + 1) % 8;
}

void random_bytes(void *buf, u32 n)
{
    u8 *p = buf;
    u32 out[16], counter = 1, i;

    random_stir((u32)time_now());
    for (i = 0; i < 8; i++) key[i] ^= pool[i];
    while (n) {
        u32 c = min_u32(n, sizeof out);
        block(counter++, out);
        memcpy(p, out, c);
        p += c;
        n -= c;
    }
    block(0, out);                      /* new key: old output cannot be recomputed */
    memcpy(key, out, sizeof key);
}
