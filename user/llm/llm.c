/* llm: a small language model that writes short stories (docs/LLM.md).
 *
 *   llm [-m MODEL] [-n N] [-temp T] [-topk K] [-seed S] [-stats] [PROMPT...]
 *
 * With a prompt, continues it and stops at the end of the story, after N new
 * tokens (default 200) or when the context is full. Without one, reads prompts
 * line by line from standard input (an empty line starts a story from nothing).
 * -temp: sampling temperature, a decimal (default 0.8; 0 = always the most likely
 * token); -topk: sample among the K most likely tokens only (default 40; 0 = all);
 * -seed: the random generator's seed (default: from the clock), so that the same
 * seed gives the same story; -stats: tokens and speed on standard error.
 * Integer arithmetic only (lm.c): the same seed gives the same text on the host
 * build and on the machine. */
#include "lm.h"
#include "tok.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef LLM_DEFAULT_MODEL
#define LLM_DEFAULT_MODEL "/usr/share/llm/stories.q8"
#endif

static struct lm model;
static struct tok tk;
static int n_new = 200, topk = 40, stats;
static int32_t temp_q16 = 52429; /* 0.8 */
static uint32_t rng;

static uint8_t *read_all(const char *path, size_t *n)
{
    int fd = open(path, O_RDONLY);
    size_t cap = 1 << 20, len = 0;
    uint8_t *buf;
    if (fd < 0)
        return NULL;
    buf = malloc(cap);
    while (buf) {
        long k;
        if (len == cap) {
            uint8_t *nb = realloc(buf, cap * 2);
            if (!nb) {
                free(buf);
                buf = NULL;
                break;
            }
            buf = nb;
            cap *= 2;
        }
        k = (long)read(fd, buf + len, cap - len);
        if (k < 0) {
            free(buf);
            buf = NULL;
        } else if (k == 0) {
            break;
        } else {
            len += (size_t)k;
        }
    }
    close(fd);
    *n = len;
    return buf;
}

/* "0.75" -> 0.75 in Q16 (no floating point); -1 when malformed */
static int32_t parse_q16(const char *s)
{
    int32_t ip = 0, num = 0, den = 1;
    if (!*s)
        return -1;
    while (*s >= '0' && *s <= '9') {
        ip = ip * 10 + (*s++ - '0');
        if (ip > 1000)
            return -1;
    }
    if (*s == '.') {
        s++;
        while (*s >= '0' && *s <= '9') {
            if (den < 100000) {
                num = num * 10 + (*s - '0');
                den *= 10;
            }
            s++;
        }
    }
    if (*s)
        return -1;
    return ip * 65536 + (int32_t)(((int64_t)num * 65536 + den / 2) / den);
}

static double now_s(int *ok)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        *ok = 0;
        return 0;
    }
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void put_token(int id)
{
    int len;
    const uint8_t *s = tok_str(&tk, id, &len);
    if (len > 0) {
        fwrite(s, 1, (size_t)len, stdout);
        fflush(stdout);
    }
}

/* Continue the text: feed EOT and the prompt, then sample. */
static int generate(const char *prompt)
{
    int plen = (int)strlen(prompt), n, i, next, made = 0, clock_ok = 1;
    uint16_t *ids;
    double t0, t1;
    while (plen > 0 && (prompt[plen - 1] == ' ' || prompt[plen - 1] == '\n' || prompt[plen - 1] == '\r'))
        plen--;
    n = tok_encode(&tk, (const uint8_t *)prompt, plen, NULL, 0);
    if (n + 1 >= model.T) {
        fprintf(stderr, "llm: the prompt is too long (%d tokens, the context holds %d)\n", n, model.T);
        return 1;
    }
    ids = malloc(sizeof(uint16_t) * (size_t)(n + 1));
    if (!ids)
        return 1;
    tok_encode(&tk, (const uint8_t *)prompt, plen, ids, n);
    fwrite(prompt, 1, (size_t)plen, stdout);
    fflush(stdout);
    t0 = now_s(&clock_ok);
    lm_reset(&model);
    for (i = -1; i < n; i++) {
        int id = i < 0 ? TOK_EOT : ids[i];
        if (i + 1 < n)
            lm_feed(&model, id);
        else
            lm_step(&model, id);
    }
    free(ids);
    t1 = now_s(&clock_ok);
    while (made < n_new) {
        next = lm_sample(&model, &rng, temp_q16, topk);
        if (next == TOK_EOT)
            break;
        put_token(next);
        made++;
        if (lm_step(&model, next) != 0)
            break;
    }
    fputc('\n', stdout);
    fflush(stdout);
    if (stats) {
        double t2 = now_s(&clock_ok);
        if (clock_ok && t2 > t1)
            fprintf(stderr, "llm: %d prompt tokens in %.2f s, %d new tokens in %.2f s (%.2f tokens/s)\n",
                    n + 1, t1 - t0, made, t2 - t1, made / (t2 - t1));
        else
            fprintf(stderr, "llm: %d prompt tokens, %d new tokens\n", n + 1, made);
    }
    return 0;
}

static void usage(void)
{
    fprintf(stderr, "usage: llm [-m MODEL] [-n N] [-temp T] [-topk K] [-seed S] [-stats] [PROMPT...]\n");
    exit(2);
}

int main(int argc, char **argv)
{
    const char *path = LLM_DEFAULT_MODEL;
    int i, seeded = 0, r = 0;
    size_t n;
    uint8_t *buf;

    for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-stats") == 0) {
            stats = 1;
            continue;
        }
        if (i + 1 >= argc)
            usage();
        if (strcmp(a, "-m") == 0) {
            path = argv[++i];
        } else if (strcmp(a, "-n") == 0) {
            n_new = atoi(argv[++i]);
        } else if (strcmp(a, "-topk") == 0) {
            topk = atoi(argv[++i]);
        } else if (strcmp(a, "-seed") == 0) {
            rng = (uint32_t)strtoul(argv[++i], NULL, 10);
            seeded = 1;
        } else if (strcmp(a, "-temp") == 0) {
            temp_q16 = parse_q16(argv[++i]);
            if (temp_q16 < 0)
                usage();
        } else {
            usage();
        }
    }
    if (!seeded) {
        struct timespec ts;
        if (clock_gettime(CLOCK_REALTIME, &ts) == 0)
            rng = (uint32_t)ts.tv_sec * 1000003u + (uint32_t)ts.tv_nsec;
    }
    buf = read_all(path, &n);
    if (!buf) {
        fprintf(stderr, "llm: cannot read the model %s\n", path);
        return 1;
    }
    if (lm_load(&model, buf, n) != 0 || tok_init(&tk, model.n_merges, model.merges) != 0) {
        fprintf(stderr, "llm: %s is not a valid model\n", path);
        return 1;
    }
    free(buf);

    if (i < argc) {
        size_t len = 0;
        char *prompt;
        int j;
        for (j = i; j < argc; j++)
            len += strlen(argv[j]) + 1;
        prompt = malloc(len + 1);
        if (!prompt)
            return 1;
        prompt[0] = 0;
        for (j = i; j < argc; j++) {
            if (j > i)
                strcat(prompt, " ");
            strcat(prompt, argv[j]);
        }
        r = generate(prompt);
        free(prompt);
    } else {
        char line[1024];
        int tty = isatty(0);
        for (;;) {
            if (tty) {
                fputs("> ", stdout);
                fflush(stdout);
            }
            if (!fgets(line, sizeof line, stdin))
                break;
            r |= generate(line);
        }
    }
    lm_free(&model);
    tok_free(&tk);
    return r;
}
