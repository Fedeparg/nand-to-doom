/* Float reference vs integer engine, on the host (docs/LLM.md §6).
 *
 *   lmeval [options] model.f16 model.q8 INPUT
 *
 * INPUT is a text file of stories separated by lines "<|endoftext|>" (tokenised
 * with the model's own tokenizer), or a token file from tools/llm/encode (*.tok).
 * Every story is fed, after TOK_EOT, to the float reference (tools/llm/ref.h) and
 * to the integer engine (user/llm/lm.c), up to the context length. At every
 * position the two next-token distributions are compared. Printed: perplexity of
 * the true next tokens under both, top-1 agreement, mean and maximum KL divergence
 * (float || integer), maximum absolute logit difference.
 * Options: -n N (at most N stories, spread evenly over the input), -min-agree P,
 * -max-kl K (mean), -max-ppl-ratio R (integer / float): fail (exit 1) when broken. */
#include "ref.h"
#include "corpus.h"
#include "../../user/llm/lm.h"
#include "../../user/llm/tok.h"

static double softmax_logp(const double *z, int V, double *lp)
{
    double mx = z[0], s = 0;
    int i;
    for (i = 1; i < V; i++)
        if (z[i] > mx)
            mx = z[i];
    for (i = 0; i < V; i++)
        s += exp(z[i] - mx);
    s = log(s) + mx;
    for (i = 0; i < V; i++)
        lp[i] = z[i] - s;
    return s;
}

int main(int argc, char **argv)
{
    struct ref r;
    struct lm m;
    struct tok tk;
    uint16_t *pairs, **stories;
    size_t *lens, n_stories = 0, n, k;
    int nm, i, maxn = 1 << 30, argi;
    double min_agree = 0, max_kl = 1e30, max_ratio = 1e30;
    double nll_f = 0, nll_q = 0, kl_sum = 0, kl_max = 0, dlogit_max = 0;
    long positions = 0, agree = 0;
    double *zq, *lpf, *lpq;
    char *buf;

    for (argi = 1; argi < argc && argv[argi][0] == '-'; argi += 2) {
        if (argi + 1 >= argc)
            break;
        if (strcmp(argv[argi], "-n") == 0)
            maxn = atoi(argv[argi + 1]);
        else if (strcmp(argv[argi], "-min-agree") == 0)
            min_agree = atof(argv[argi + 1]);
        else if (strcmp(argv[argi], "-max-kl") == 0)
            max_kl = atof(argv[argi + 1]);
        else if (strcmp(argv[argi], "-max-ppl-ratio") == 0)
            max_ratio = atof(argv[argi + 1]);
        else
            break;
    }
    if (argc - argi != 3) {
        fprintf(stderr, "usage: lmeval [-n N] [-min-agree P] [-max-kl K] [-max-ppl-ratio R] "
                        "model.f16 model.q8 INPUT\n");
        return 2;
    }
    if (ref_load(&r, argv[argi], &nm, &pairs) != 0) {
        fprintf(stderr, "lmeval: %s: not a float model\n", argv[argi]);
        return 1;
    }
    buf = read_file(argv[argi + 1], &n);
    if (!buf || lm_load(&m, (const uint8_t *)buf, n) != 0) {
        fprintf(stderr, "lmeval: %s: not an integer model\n", argv[argi + 1]);
        return 1;
    }
    free(buf);
    if (m.V != r.c.V || m.d != r.c.d || m.L != r.c.L || m.T != r.c.T ||
        memcmp(m.merges, pairs, 4 * (size_t)nm) != 0) {
        fprintf(stderr, "lmeval: the two models differ in shape or vocabulary\n");
        return 1;
    }
    if (tok_init(&tk, nm, pairs) != 0)
        return 1;

    /* stories as token arrays, each beginning with TOK_EOT */
    buf = read_file(argv[argi + 2], &n);
    if (!buf)
        return 1;
    if (n >= 12 && memcmp(buf, "N2DTOK01", 8) == 0) {
        size_t nt = get_u32((unsigned char *)buf + 8), j, cnt = 0;
        uint16_t *all = malloc(sizeof(uint16_t) * (nt + 1));
        for (j = 0; j < nt; j++) {
            all[j] = (uint16_t)((unsigned char)buf[12 + 2 * j] | (unsigned char)buf[13 + 2 * j] << 8);
            cnt += all[j] == TOK_EOT;
        }
        stories = malloc(sizeof *stories * cnt);
        lens = malloc(sizeof *lens * cnt);
        for (j = 0; j < nt; j++) {
            if (all[j] == TOK_EOT) {
                stories[n_stories] = all + j;
                lens[n_stories++] = 1;
            } else if (n_stories) {
                lens[n_stories - 1]++;
            }
        }
    } else {
        struct corpus c;
        free(buf);
        if (corpus_load(argv[argi + 2], &c) != 0)
            return 1;
        stories = malloc(sizeof *stories * (c.n_stories + 1));
        lens = malloc(sizeof *lens * (c.n_stories + 1));
        for (k = 0; k < c.n_stories; k++) {
            const uint8_t *p = (const uint8_t *)c.text + c.start[k];
            int cnt = tok_encode(&tk, p, (int)c.len[k], NULL, 0);
            stories[k] = malloc(sizeof(uint16_t) * (size_t)(cnt + 1));
            stories[k][0] = TOK_EOT;
            tok_encode(&tk, p, (int)c.len[k], stories[k] + 1, cnt);
            lens[k] = (size_t)cnt + 1;
        }
        n_stories = c.n_stories;
    }

    zq = malloc(sizeof(double) * (size_t)m.V);
    lpf = malloc(sizeof(double) * (size_t)m.V);
    lpq = malloc(sizeof(double) * (size_t)m.V);
    {
        size_t use = n_stories < (size_t)maxn ? n_stories : (size_t)maxn, s;
        for (s = 0; s < use; s++) {
            size_t idx = s * n_stories / use, len = lens[idx], t;
            const uint16_t *st = stories[idx];
            if (len > (size_t)m.T + 1)
                len = (size_t)m.T + 1;
            r.n_past = 0;
            lm_reset(&m);
            for (t = 0; t + 1 < len; t++) {
                int bf = 0, bq = 0, tgt = st[t + 1];
                double kl = 0;
                ref_step(&r, st[t]);
                lm_step(&m, st[t]);
                for (i = 0; i < m.V; i++) {
                    double dlt;
                    zq[i] = m.logits[i] / 65536.0;
                    dlt = fabs(zq[i] - r.logits[i]);
                    if (dlt > dlogit_max)
                        dlogit_max = dlt;
                    if (r.logits[i] > r.logits[bf])
                        bf = i;
                    if (m.logits[i] > m.logits[bq])
                        bq = i;
                }
                softmax_logp(r.logits, m.V, lpf);
                softmax_logp(zq, m.V, lpq);
                for (i = 0; i < m.V; i++)
                    kl += exp(lpf[i]) * (lpf[i] - lpq[i]);
                kl_sum += kl;
                if (kl > kl_max)
                    kl_max = kl;
                nll_f -= lpf[tgt];
                nll_q -= lpq[tgt];
                agree += bf == bq;
                positions++;
            }
        }
        printf("lmeval: %zu stories, %ld positions\n", use, positions);
    }
    if (positions == 0)
        return 1;
    {
        double ppl_f = exp(nll_f / positions), ppl_q = exp(nll_q / positions);
        double ag = (double)agree / positions, klm = kl_sum / positions;
        int ok = ag >= min_agree && klm <= max_kl && ppl_q / ppl_f <= max_ratio;
        printf("perplexity: float %.3f, integer %.3f (ratio %.4f); loss float %.4f integer %.4f nats/token\n",
               ppl_f, ppl_q, ppl_q / ppl_f, nll_f / positions, nll_q / positions);
        printf("top-1 agreement %.2f%%; KL(float||integer) mean %.5f max %.4f nats; max |logit diff| %.4f\n",
               100 * ag, klm, kl_max, dlogit_max);
        if (!ok)
            printf("lmeval: FAIL (limits: agreement >= %.4f, mean KL <= %.5f, perplexity ratio <= %.4f)\n",
                   min_agree, max_kl, max_ratio);
        return ok ? 0 : 1;
    }
}
