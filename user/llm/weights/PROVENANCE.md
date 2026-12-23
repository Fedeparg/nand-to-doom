# Provenance of `stories.f16`

`stories.f16` holds the float parameters (IEEE binary16) and the BPE merges of
the language model of `/bin/llm` (docs/LLM.md). The integer model the machine
runs (`stories.q8`) is made from it at build time by `tools/llm/quant.c`.

* **What it is**: a "Result" of "Computational Use" of the TinyStories data, in
  the terms of the data's licence, CDLA-Sharing-1.0. The share-alike terms of
  that licence apply to the Data and its modifications, not to Results. No text
  of the corpus is stored here or anywhere in the repository. The repository is
  private.
* **Model**: run `m160` of docs/LLM.md §7: V = 2048, d = 160, L = 6, H = 5,
  F = 448, T = 256; 2,278,560 parameters. Held-out loss 1.314 nats/token
  (TinyStories-valid, 1024 sequences, at the end of training).
* **Data**: TinyStories V2 (GPT-4), `roneneldan/TinyStories` at commit
  `f54c09fd23315a6f9c86f9dc80f725de7d8f9c64`. Vocabulary: `bpe -v 2048` on bytes
  [0, 75,000,000) of `TinyStoriesV2-GPT4-train.txt` (`tools/llm/fetch`, sha256 in
  that script and in `docs/THIRD_PARTY.md`). Training: the whole
  `TinyStoriesV2-GPT4-train.txt` (sha256
  `6418d412de72888f52b5142c761ac21a582f7d1166f0bfbdb5f03ccfdec90443`), tokenised
  by `tools/llm/encode.c`: 605,703,177 tokens. `TinyStoriesV2-GPT4-valid.txt`
  held out.
* **Training**: `tools/llm/train_torch.py` (our model, written with PyTorch tensors;
  `tests/llm` shows it computes the same loss and gradient as our C trainer) on an
  RTX 3080 in the `ml-lab` container of the NAS (DECISIONS.md #21), PyTorch
  2.14.1+cu130, 829 s:
  `--d 160 --L 6 --H 5 --F 448 --T 256 --B 64 --steps 30000 --warmup 500 --lr 2e-3 --wd 0.1 --seed 1`.
* **How to make it again**: `make -C user/llm vocab`, `tools/llm/nas-train setup`,
  `make -C user/llm weights-gpu` (queues the run), and when `tools/llm/nas-train
  status` shows it done, `make -C user/llm weights-gpu-get`. GPU training with
  the same seed reproduces the curve, not necessarily every bit. Committing the
  file is a convenience; `make -C user/llm weights` trains the same kind of model
  with the C reference trainer on the CPU instead (slow).
