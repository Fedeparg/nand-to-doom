# Provenance of `stories.f16`

**Interim file (2026-12-23):** the committed `stories.f16` is still the *tiny*
pipeline model (246,080 parameters: `-V 2048 -d 64 -L 2 -H 2 -F 192 -T 128 -B 16
-steps 600 -warmup 50 -lr 2e-3 -seed 1`, held-out loss 3.36 nats/token), made with
`build/llm/train -ckpt tiny.ckpt -data train.tok -valid valid.tok <those options>`
and `train -export`. The real model below replaces it when its training ends.

`stories.f16` holds the float parameters (IEEE binary16) and the BPE merges of
the language model of `/bin/llm` (docs/LLM.md). The integer model the machine
runs (`stories.q8`) is made from it at build time by `tools/llm/quant.c`.

* **What it is**: a "Result" of "Computational Use" of the TinyStories data, in
  the terms of the data's licence, CDLA-Sharing-1.0. The share-alike terms of
  that licence apply to the Data and its modifications, not to Results. No text
  of the corpus is stored here or anywhere in the repository. The repository is
  private.
* **Data**: TinyStories V2 (GPT-4), `roneneldan/TinyStories` at commit
  `f54c09fd23315a6f9c86f9dc80f725de7d8f9c64`: bytes [0, 75,000,000) of
  `TinyStoriesV2-GPT4-train.txt` for training, `TinyStoriesV2-GPT4-valid.txt`
  held out. Fetched and checked by `tools/llm/fetch` (sha256 in that script and
  in `docs/THIRD_PARTY.md`).
* **How to make it again**: `make -C user/llm weights`, run as
  `tools/heavy timeout 1500 make -C user/llm weights` and repeated until it
  prints `weights: done` (each run trains for at most 23 minutes and resumes
  from `build/llm/stories.ckpt`). That target fetches the data, trains the
  tokenizer (`bpe -v 2048`), tokenises both files and trains with
  `-V 2048 -d 128 -L 6 -H 4 -F 384 -T 256 -B 32 -steps 6000 -warmup 300 -lr 2e-3 -wd 0.1 -seed 1 -threads 2`
  (the variables `MODEL` and `HYPER` of `user/llm/Makefile`), then exports.
  Committing the file is a convenience: everything else in the build and the
  tests starts from it, and the pipeline above regenerates it.
* **Determinism**: the same trainer source, compiler (host GCC 15.2,
  `-O3 -march=x86-64-v3 -ffp-contract=fast`), C library (glibc `expf`) and
  thread count give the same bits, however the training is cut into runs.
* **Training record**: see the table in docs/LLM.md §7 (steps, held-out loss).
