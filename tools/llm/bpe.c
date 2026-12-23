/* Byte-pair-encoding trainer (docs/LLM.md §3).
 *
 *   bpe -v VOCAB -o vocab.bin corpus.txt     train VOCAB - 257 merges
 *   bpe -d vocab.bin                          print the merges
 *
 * The corpus is normalised (corpus.h) and cut into words (tok_word_len); the
 * distinct words are counted, and the most frequent adjacent pair over all
 * words is merged, again and again (ties: the smaller pair (a << 16 | b)).
 * Deterministic. vocab.bin: "N2DBPE01", u32 n_merges, n_merges x (u16 a, u16 b),
 * little-endian. */
#include "corpus.h"
#include "../../user/llm/tok.h"

#include <stdint.h>

struct word {
    uint16_t len, n;   /* bytes, current number of ids */
    uint32_t off;      /* into ids */
    uint64_t count;
};

static struct word *words;
static size_t n_words, cap_words;
static uint8_t *wbytes;     /* the bytes of every word (TOK_MAX_WORD apart) */
static uint16_t *ids;       /* current ids of every word (TOK_MAX_WORD apart) */
static int64_t *wtab;       /* word hash table: index + 1 */
static size_t wmask;

static uint64_t hash_bytes(const uint8_t *s, int n)
{
    uint64_t h = 1469598103934665603u;
    int i;
    for (i = 0; i < n; i++)
        h = (h ^ s[i]) * 1099511628211u;
    return h;
}

static void grow_words(void)
{
    size_t i, ncap = cap_words ? cap_words * 2 : 1 << 16;
    words = realloc(words, ncap * sizeof *words);
    wbytes = realloc(wbytes, ncap * TOK_MAX_WORD);
    ids = realloc(ids, ncap * TOK_MAX_WORD * sizeof *ids);
    free(wtab);
    wtab = calloc(ncap * 2, sizeof *wtab);
    if (!words || !wbytes || !ids || !wtab) {
        fprintf(stderr, "bpe: out of memory\n");
        exit(1);
    }
    cap_words = ncap;
    wmask = ncap * 2 - 1;
    for (i = 0; i < n_words; i++) {
        uint64_t h = hash_bytes(wbytes + (size_t)i * TOK_MAX_WORD, words[i].len);
        while (wtab[h & wmask])
            h++;
        wtab[h & wmask] = (int64_t)i + 1;
    }
}

static void add_word(const uint8_t *s, int n)
{
    uint64_t h = hash_bytes(s, n);
    int i;
    for (;; h++) {
        int64_t k = wtab ? wtab[h & wmask] : 0;
        struct word *w;
        if (!wtab || k == 0)
            break;
        w = &words[k - 1];
        if (w->len == n && memcmp(wbytes + (size_t)(k - 1) * TOK_MAX_WORD, s, (size_t)n) == 0) {
            w->count++;
            return;
        }
    }
    if (n_words + 1 > cap_words / 2 * 1 + cap_words / 4 || !wtab) {
        grow_words();
        h = hash_bytes(s, n);
        while (wtab[h & wmask])
            h++;
    }
    words[n_words].len = (uint16_t)n;
    words[n_words].n = (uint16_t)n;
    words[n_words].off = (uint32_t)(n_words * TOK_MAX_WORD);
    words[n_words].count = 1;
    memcpy(wbytes + n_words * TOK_MAX_WORD, s, (size_t)n);
    for (i = 0; i < n; i++)
        ids[n_words * TOK_MAX_WORD + (size_t)i] = s[i];
    wtab[h & wmask] = (int64_t)n_words + 1;
    n_words++;
}

/* pair counts: open addressing over (a << 16 | b) */
static uint32_t *pkey;
static uint64_t *pcount;
static size_t pmask;

static void count_pair(uint32_t key, uint64_t c)
{
    uint64_t h = (uint64_t)key * 0x9E3779B97F4A7C15u;
    h ^= h >> 29;
    for (;; h++) {
        size_t i = h & pmask;
        if (pkey[i] == key + 1) {
            pcount[i] += c;
            return;
        }
        if (pkey[i] == 0) {
            pkey[i] = key + 1;
            pcount[i] = c;
            return;
        }
    }
}

static int write_vocab(const char *path, const uint16_t *pairs, int n)
{
    FILE *f = fopen(path, "wb");
    unsigned char hdr[12] = "N2DBPE01";
    int i;
    if (!f)
        return -1;
    hdr[8] = (unsigned char)n;
    hdr[9] = (unsigned char)(n >> 8);
    hdr[10] = hdr[11] = 0;
    fwrite(hdr, 1, 12, f);
    for (i = 0; i < 2 * n; i++) {
        fputc(pairs[i] & 0xff, f);
        fputc(pairs[i] >> 8, f);
    }
    return fclose(f);
}

static int dump(const char *path)
{
    size_t n;
    char *buf = corpus_read_file(path, &n);
    struct tok t;
    uint16_t *pairs;
    int nm, i;
    if (!buf || n < 12 || memcmp(buf, "N2DBPE01", 8) != 0) {
        fprintf(stderr, "bpe: %s: not a vocabulary\n", path);
        return 1;
    }
    nm = (unsigned char)buf[8] | (unsigned char)buf[9] << 8;
    pairs = malloc(sizeof(uint16_t) * 2 * (size_t)nm);
    for (i = 0; i < 2 * nm; i++)
        pairs[i] = (uint16_t)((unsigned char)buf[12 + 2 * i] | (unsigned char)buf[13 + 2 * i] << 8);
    if (tok_init(&t, nm, pairs) != 0) {
        fprintf(stderr, "bpe: %s: invalid merges\n", path);
        return 1;
    }
    for (i = TOK_FIRST_MERGE; i < t.n_vocab; i++) {
        int len, j;
        const uint8_t *s = tok_str(&t, i, &len);
        printf("%d\t'", i);
        for (j = 0; j < len; j++)
            putchar(s[j] == '\n' ? '|' : s[j]);
        printf("'\n");
    }
    return 0;
}

int main(int argc, char **argv)
{
    int vocab = 1024, i, m, n_merges;
    const char *out = NULL;
    struct corpus c;
    uint16_t *pairs;
    size_t s, total_ids = 0, total_bytes = 0;

    for (i = 1; i < argc && argv[i][0] == '-'; i++) {
        if (strcmp(argv[i], "-v") == 0 && i + 1 < argc)
            vocab = atoi(argv[++i]);
        else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc)
            out = argv[++i];
        else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc)
            return dump(argv[i + 1]);
        else
            break;
    }
    if (i + 1 != argc || !out || vocab <= TOK_FIRST_MERGE || vocab > 65535) {
        fprintf(stderr, "usage: bpe -v VOCAB -o vocab.bin corpus.txt | bpe -d vocab.bin\n");
        return 2;
    }
    if (corpus_load(argv[i], &c) != 0) {
        fprintf(stderr, "bpe: cannot read %s\n", argv[i]);
        return 1;
    }
    for (s = 0; s < c.n_stories; s++) {
        const uint8_t *p = (const uint8_t *)c.text + c.start[s];
        size_t pos = 0, len = c.len[s];
        while (pos < len) {
            int wl = tok_word_len(p + pos, (int)(len - pos));
            add_word(p + pos, wl);
            pos += (size_t)wl;
        }
        total_bytes += len;
    }
    fprintf(stderr, "bpe: %zu stories (%zu dropped), %zu bytes, %zu distinct words\n",
            c.n_stories, c.dropped, total_bytes, n_words);

    n_merges = vocab - TOK_FIRST_MERGE;
    pairs = malloc(sizeof(uint16_t) * 2 * (size_t)n_merges);
    {
        size_t psize = 1;
        while (psize < n_words * TOK_MAX_WORD / 4 + 1024)
            psize *= 2;
        pkey = malloc(psize * sizeof *pkey);
        pcount = malloc(psize * sizeof *pcount);
        pmask = psize - 1;
        if (!pairs || !pkey || !pcount)
            return 1;
    }
    for (m = 0; m < n_merges; m++) {
        size_t w, k;
        uint32_t best = 0;
        uint64_t bestc = 0;
        int a, b, id = TOK_FIRST_MERGE + m;
        memset(pkey, 0, (pmask + 1) * sizeof *pkey);
        for (w = 0; w < n_words; w++) {
            uint16_t *x = ids + words[w].off;
            int j;
            for (j = 0; j + 1 < words[w].n; j++)
                count_pair((uint32_t)x[j] << 16 | x[j + 1], words[w].count);
        }
        for (k = 0; k <= pmask; k++) {
            if (pkey[k] && (pcount[k] > bestc || (pcount[k] == bestc && pkey[k] - 1 < best))) {
                bestc = pcount[k];
                best = pkey[k] - 1;
            }
        }
        if (bestc == 0) {
            fprintf(stderr, "bpe: only %d merges possible\n", m);
            n_merges = m;
            break;
        }
        a = (int)(best >> 16);
        b = (int)(best & 0xffff);
        pairs[2 * m] = (uint16_t)a;
        pairs[2 * m + 1] = (uint16_t)b;
        for (w = 0; w < n_words; w++) {
            uint16_t *x = ids + words[w].off;
            int j, o = 0, n = words[w].n;
            for (j = 0; j < n; j++) {
                if (j + 1 < n && x[j] == a && x[j + 1] == b) {
                    x[o++] = (uint16_t)id;
                    j++;
                } else {
                    x[o++] = x[j];
                }
            }
            words[w].n = (uint16_t)o;
        }
    }
    for (s = 0; s < n_words; s++)
        total_ids += words[s].n * words[s].count;
    fprintf(stderr, "bpe: %d merges, %.3f bytes per token on the training text\n", n_merges,
            (double)total_bytes / (double)total_ids);
    if (write_vocab(out, pairs, n_merges) != 0) {
        fprintf(stderr, "bpe: cannot write %s\n", out);
        return 1;
    }
    return 0;
}
