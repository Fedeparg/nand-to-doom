# The small language model (`/bin/llm`)

A transformer that writes short children's stories, trained from scratch (on a GPU
with our own PyTorch script, checked against our own C trainer), run by an
integer-only inference engine that `ncc -O2` compiles for the machine.

```
$ llm -seed 1 Once upon a time
Once upon a time, there was a jolly hippo. He lived in a big pond with his friends.
The friends liked to play games with the hippo. ...   (more in §8)
```

Everything is ours: the tokenizer and its trainer, the architecture, the trainer
(forward pass, manual backpropagation, AdamW), the quantiser, the float reference
and the integer engine. Papers were used as specifications only (§9). The only
third-party piece is the training text.

| Piece | Where |
|---|---|
| corpus download (pinned, checksummed) | `tools/llm/fetch` |
| corpus normalisation | `tools/llm/corpus.h` |
| BPE trainer, corpus tokeniser | `tools/llm/bpe.c`, `tools/llm/encode.c` |
| reference trainer (C, CPU) | `tools/llm/train.c`, layout and float model file in `tools/llm/model.h` |
| GPU trainer (PyTorch, on a remote machine) and its driver | `tools/llm/train_torch.py`, `tools/llm/gpu-train` |
| quantiser | `tools/llm/quant.c` |
| float reference inference, evaluator | `tools/llm/ref.h`, `tools/llm/lmeval.c` |
| tokenizer (shared by host and machine) | `user/llm/tok.c` |
| integer engine (shared) | `user/llm/lm.c` |
| the program | `user/llm/llm.c`; its window on the desktop, `desktop/apps/stories.c` (§8b) |
| committed float weights, provenance | `user/llm/weights/` |
| tests | `tests/llm/` (`make -C user/llm check`, `test`) |

## 1. Constraints and the choices they force

* **No FPU, about 100 M instructions per second.** Soft-float costs tens of
  instructions per operation, so inference is integer only: int8 weights, int32
  and int16 activations, tables for `exp` and the sigmoid. A token's cost is
  dominated by multiply-accumulates (MACs), one per weight, so the parameter count
  sets the speed. The target, 5 tokens/s at the 100 MHz timebase, is 20 M
  instructions per token.
* **Training** was planned for the host CPU (a few CPU-hours: ~1.5 M parameters,
  ~20-40 M tokens). DECISIONS.md #21 moved it to a machine with a GPU (§4b): a run of
  500 M tokens takes 15-30 minutes there, so the model size is now set by the
  inference budget in the machine, not by training cost (§7).
* **TinyStories** (Eldan and Li, 2023) shows that models of 1-30 M parameters
  write coherent stories when the text is restricted to a small child's
  vocabulary. At our size the result is grammatical, locally coherent text
  with frequent lapses in plot: see §8 for honest samples.

## 2. Architecture

Decoder-only transformer, pre-norm:

* byte-level BPE vocabulary of V = 2048 tokens (256 bytes, an end-of-story token,
  1791 merges), learned absolute position embeddings, context T = 256 tokens;
* L = 6 blocks of width d = 128: RMSNorm → causal multi-head attention (4 heads of
  32) → residual; RMSNorm → SwiGLU feed-forward (hidden 384) → residual;
* final RMSNorm, output logits through the token embedding (tied weights);
* no biases. Initialisation: normal(0, 0.02), the two residual output matrices
  scaled by 1/sqrt(2L).

Parameters: 2048×128 (embedding) + 256×128 (positions) + 6 × (4×128² + 3×128×384 +
2×128) + 128 = 1,574,528. MACs per token: 6 × (4×128² + 3×128×384) + 2048×128 =
1,540,096 for the matrices, plus 2 × 128 × t for attention at position t.

Why these: d = 128 and 6 layers is the depth/width balance TinyStories found to
work at this size; 4 heads of 32 keep the integer attention product within int32
(§5). SwiGLU (Shazeer, 2020) gives more per parameter than a ReLU MLP at the same
cost. A larger vocabulary would compress better (3.62 bytes per token at 2048,
3.14 at 1024) but its output layer costs d MACs per vocabulary entry for every token.

## 3. Tokenizer

* **Normalisation** (`corpus.h`): typographic quotes, dashes and the ellipsis
  become ASCII; each line is stripped and its spaces collapsed; empty lines go.
  Stories that still contain another non-ASCII byte or a control character are
  dropped (11 of 91,345 in the training text).
* **Words**: an optional single leading space plus a run of letters, of digits or
  of bytes ≥ 0x80, or one other byte; a newline is a word of its own. Merges never
  cross word boundaries.
* **Training**: distinct words are counted, then the most frequent adjacent pair
  over all words (weighted by count) is merged, repeatedly; ties go to the
  smaller pair. Deterministic; 2 s for 73 MB.
* **Encoding** applies merges inside each word in rank order (lowest rank pair
  first), which reproduces the training segmentation. Any byte string round-trips.
  Decoding concatenates token bytes.
* Ids: 0-255 bytes, 256 = end of story (`<|endoftext|>`), 257+k = merge k.

## 4. Training

`tools/llm/train.c`, float32 on the host:

* Forward and backward passes written by hand for every layer: embeddings,
  RMSNorm, matrix products, causal softmax attention, SwiGLU, tied output and
  cross-entropy. The gradient is checked against central finite differences in a
  double-precision build (`train -gradcheck`, part of `check`: worst relative error
  about 1e-7).
* AdamW (β = 0.9, 0.95; weight decay 0.1 on matrices and the embedding), gradient
  clipped at norm 1, learning rate warmed up linearly over 300 steps to 2e-3 then
  cosine-decayed to 2e-4.
* Batches: 32 sequences of 257 tokens, each starting at a story boundary
  (the end-of-story token at position 0, as at inference time); a story shorter
  than the context runs into the next one.
* **Determinism**: the batch of step s depends only on the seed and s; each of the
  2 threads owns a fixed half of the batch and its own gradient buffer; the
  buffers are added in a fixed order. Same binary, same flags, same thread count →
  same bits.
* **Checkpoint and resume**: the checkpoint holds the parameters, both Adam
  moments and the step; it is written to a temporary file and renamed. A run with
  `-time S` stops by itself before S seconds and writes it; the next run
  continues exactly as an uninterrupted run would (`check` compares 12 steps in
  one run with 12 one-step runs, byte for byte).
* Speed: every matrix product goes through one register-blocked kernel (4 × 16
  results held in vector registers while the inner dimension runs); attention
  keeps keys and values also transposed per head so that every inner loop is a
  contiguous `y += a·x`; `expf` is computed once per softmax/sigmoid element and
  stored for the backward pass. GCC (`-O3 -march=x86-64-v3 -ffp-contract=fast`)
  vectorises all of it; the exact spelling of the kernel matters (a 2-D
  accumulator array with constant bounds stays in registers, four separate
  arrays were spilled and ran 10× slower). About 5,000 tokens/s on two threads of
  the shared host (gprof-guided: the first version spent half its time in double
  `exp`). The trainer is host-only C99 plus POSIX threads; it is not part of the
  system image.

## 4b. Training on the GPU

`tools/llm/train_torch.py` states the same model again with PyTorch tensors
(plain matrices and functions, no model library): same parameter layout, same
initialisation rule, RMSNorm, attention, SwiGLU, tied output, same AdamW
settings, clipping and schedule, story-aligned batches. PyTorch is a training
tool here, like GCC elsewhere; everything the machine runs comes from our code.

* **It is the same model, checked**: `train_torch.py --fixture` writes a small
  model, a batch and the loss and gradient PyTorch computes in float64;
  `train -fixture` (our C trainer, double build) recomputes both. Loss equal to
  12 digits, gradient within 5e-15 relative to its largest entry (`check`;
  the float32 build agrees to 2e-6).
* Products run in bfloat16 under autocast, parameters and optimiser state in
  float32. Checkpoints every 10 minutes, resumable; deterministic algorithms on.
* Where: a Docker container on a machine with a GPU (an RTX 3080 for the committed
  weights), only under one directory of it, driven from here by `tools/llm/gpu-train`
  (`setup`, `launch NAME ARGS`, `status`, `get NAME`): the vocabulary is the one
  built here, the encoder is ours compiled with gcc in the container, runs are
  queued one at a time in pueue.
* Data: the whole TinyStories V2 training file (2.23 GB, sha256
  `6418d412…0443`; 2,717,229 stories, 605.7 M tokens after normalisation,
  3.622 bytes per token), downloaded inside the container and deleted after
  tokenisation. Held out: TinyStories-valid, as before.
* Runs: B = 64 sequences of 256 tokens, 30,000 steps (492 M tokens, 0.8
  epoch), warmup 500 steps to 2e-3, cosine to 2e-4, weight decay 0.1, seed 1.

## 5. Integer inference

`user/llm/lm.c`, N2D-C, compiled by the host GCC for the tests and by `ncc -O2` for
the machine; both builds produce the same bits (`check` compares token streams).

Number formats:

* **Q16**: int32 with 16 fractional bits; the residual stream, every matrix
  product's output, the logits.
* **block**: int16 mantissas |m| ≤ 8191 and one power-of-two exponent per vector
  (per head for attention); the input of every product. Converting a Q16 vector
  shifts it right just enough for its largest element to fit in 13 bits.
* **weights**: int8 per row, symmetric, scale = max|w|/127, kept as a 15-bit
  mantissa and an exponent.

Per token:

1. x = dequantised token embedding + position embedding (Q16).
2. Per block: RMSNorm (integer square root of the mean square, one 64-bit
   division per element) to block form; q, k, v = int8 × int16 products
   accumulated in int32 (|acc| ≤ 127 × 8191 × 2048 < 2³¹), rescaled to Q16 with
   one 64-bit multiply per output. k and v go to the cache in block form with one
   exponent per head and position. Scores are int32 dot products (8191² × 32 <
   2³¹); softmax subtracts the maximum and reads `exp(-x)` from a 1025-entry
   table with linear interpolation (Q20); weights are normalised to Q15 and
   shifted to the largest value exponent, so the weighted sum stays below 2²⁸.
   The output projection is added to x. RMSNorm again; the two SwiGLU products;
   SiLU from a sigmoid table (1025 entries over [-16, 16], interpolated);
   the down projection is added to x.
3. Final RMSNorm and the output matrix: Q16 logits.

The RMSNorm gains are folded into the following matrices, and 1/sqrt(32) into
the query matrix, before quantisation; the tables are computed by the quantiser
in double precision and stored in the model file, so the machine never touches
floating point. Signed shifts go through helpers with floor semantics, sums of
the residual stream saturate: nothing depends on implementation-defined or
undefined behaviour.

**Sampling** (integer): temperature as a Q16 number parsed from the decimal
string; logits minus the maximum, times 1/temperature, through the exp table;
optional top-k; a 32-bit counter-based generator (`-seed`); the token is found by
walking the cumulative sum. Temperature 0 is argmax.

**Inner loop.** Weights are stored four rows interleaved, so each 16-bit
activation is loaded once for four rows: `ncc -O2` produces 55 instructions per
16 MACs (3.4 per MAC; the plain loop was 4.6).

## 6. Tests (`make -C user/llm check`, under 2 minutes; `test` adds more)

| Test | What | Bound |
|---|---|---|
| tokenizer | round trip of our own stories, every byte value, 2000 random strings; fast BPE = a slow, independent statement of BPE on every word | exact |
| gradient check | trainer gradients vs central differences, double precision, every tensor kind | relative error < 1e-6 |
| resume | 12 steps in one run = 12 runs of one step each, checkpoint bytes | identical |
| float vs integer | `tests/llm/stories.txt` (our own text, not from the corpus): top-1 agreement, mean KL, perplexity ratio | ≥ 95 %, ≤ 0.01 nats, ≤ 1.02 |
| host vs machine | `llm` built for the host vs the `ncc -O2` binary under `n2d-emu --user`, 5 seeds/temperatures | identical text |
| `test`: held-out | 400 stories of TinyStories-valid: perplexity float and integer | agreement ≥ 90 %, ratio ≤ 1.05 |
| `test`: kernel | our kernel boots from a disk image with `llm`; two runs from `/etc/autorun` | identical to host |

## 7. Results

Three sizes, trained the same way on the GPU (§4b, 30,000 steps, 492 M tokens
each), quantised by `tools/llm/quant.c`, measured on the machine with
`n2d-emu --stats --user` (instructions per generated token = the difference
between `-n 101` and `-n 1`, prompt "Once upon a time", i.e. the first 100
tokens of a story; attention adds 2·d·t MACs per layer at position t, so late
tokens of a 256-token context cost ~10-15 % more). Held-out perplexity: 100 stories
of TinyStories-valid (19,610 positions), per token of our 2048-token vocabulary.

| run | d / L / H / F | parameters | held-out loss (end) | perplexity float / integer | top-1 float = integer | instructions per token | tokens/s at 100 MIPS | `stories.f16` / `.q8` |
|---|---|---|---|---|---|---|---|---|
| m128 | 128 / 6 / 4 / 384 | 1,574,528 | 1.385 | 4.069 / 4.071 | 98.2 % | 7.55 M | 13.2 | 3.1 MB / 1.9 MB |
| **m160** | 160 / 6 / 5 / 448 | 2,275,360 | 1.314 | 3.765 / 3.771 | 98.5 % | 10.4 M | **9.6** | 4.6 MB / 2.7 MB |
| m192 | 192 / 8 / 6 / 512 | 3,984,576 | 1.215 | 3.436 / 3.438 | 98.8 % | 17.7 M | 5.7 | 8.0 MB / 4.5 MB |

Held-out loss (256 sequences) during training, nats per token:

| step | 5,000 | 10,000 | 15,000 | 20,000 | 25,000 | 30,000 |
|---|---|---|---|---|---|---|
| m128 | 1.659 | 1.574 | 1.525 | 1.477 | 1.426 | 1.405 |
| m160 | 1.597 | 1.517 | 1.462 | 1.407 | 1.361 | 1.336 |
| m192 | 1.506 | 1.422 | 1.370 | 1.310 | 1.263 | 1.236 |

GPU time: 10.5, 13.8 and 20 minutes. None of the curves has flattened, so a
longer run would still help each size.

**The shipped model is m160**: about twice the 5 tokens/s target, and its
`stories.f16` fits the 5 MB budget for committed weights. m192 is clearly better
(0.1 nats per token), but at 5.7 tokens/s it meets the target with almost no margin, and its weights
are 8 MB; `make -C user/llm weights-gpu-get GPU_RUN=m192` installs it locally.
On the full `test` set (400 held-out stories) m160 scores perplexity 3.720
float, 3.725 integer (ratio 1.0013), top-1 agreement 98.4 %. Loading the model
and the prompt takes about 100 M instructions (1 s). On our kernel booted from a
disk image, `llm` produces the same text as the host build (`make -C user/llm test`).

For scale: the interim tiny model (246 K parameters, 600 CPU steps) had a held-out
loss of 3.36; the C trainer's first CPU chunk of the planned 1.57 M model reached
4.57 at step 160.

## 8. Samples

m160, as installed, `llm` on the machine (the host build produces the same text):

```
$ llm -seed 1 -n 120 Once upon a time
Once upon a time, there was a jolly hippo. He lived in a big pond with his friends.
The friends liked to play games with the hippo. They would swim and laugh all day
long. They would play games like hide and seek.
One day, the incredible hippo said to his friends, "Let's play a race!" All the
friends agreed, and they tried to win. The incredible hippo was very fast, and his
friends were excited to have the race.
The big race was very hard, but the friends were

$ llm -seed 3 -n 120 Tom and Lily went to the park
Tom and Lily went to the park with Mom and Dad. They saw a big slide and ran to the
slide. Tom climbed up the ladder and slid down all the steps. Lily laughed and said,
"That was fun, Tom!"
"Be careful, Tom!" Lily said, and she looked down from the ladder. Tom felt the wind
on his hair and the sun on his face. He shouted, "Come on, Lily!" and jumped off the
ladder.
Lily followed him, but she did not see the water. The water was cold and wet

$ llm -seed 2 -n 120 The little dog
The little dog was very excited, he was going to the park with his mom. He ran to
the park and saw lots of pretty flowers. He ran back to his mom and said "What is
this?"
His mom smiled and said "That is a nice park, the park's very pretty, it was so nice
of you. I made a bridge for us to use!"
...

$ llm -temp 0 -n 80 Once upon a time
Once upon a time, there was a little girl named Lily. She had a big, red ball that
she loved to play with. One day, she went to the park with her mom and dad.
At the park, Lily saw a boy named Tim. Tim was playing with a ball. Lily wanted to
play too, so she asked Tim if he wanted to play with her ball. Tim said yes, and
```

Grammatical and locally coherent; plots drift (a mother who "made a bridge").

## 8b. On the desktop

Stories (`desktop/apps/stories.c`, in the menu) asks how the story begins and shows it as it is written. The
model is not linked into it: it runs `llm -seed N BEGINNING` as a child and reads a pipe, because a token takes
about 100 ms and a window has a single thread. "Another one" adds one to the seed, which the window shows, so that
the same story can be had on the console. Stop, another story, closing the window and the end of the
desktop kill the child; if Stories itself is killed, the child ends at its next token, by SIGPIPE. Without `/bin/llm` or its model the window
says so. `stories [-seed N] [BEGINNING...]` fills in the field, for tests and the tour. The window is
part of what rebuilds itself, like the rest of the desktop; `llm` and its model are not.

Tests: `make -C desktop check` (with a stand-in for `llm`), `tests/e2e/desktop` (with the real one),
`make -C desktop test` (with the real one if `make -C user/llm install` has put it in the staging tree).

## 9. Sources (specifications only)

* Vaswani et al., "Attention Is All You Need", 2017 (the transformer).
* Zhang and Sennrich, "Root Mean Square Layer Normalization", 2019.
* Shazeer, "GLU Variants Improve Transformer", 2020 (SwiGLU).
* Sennrich, Haddow and Birch, "Neural Machine Translation of Rare Words with
  Subword Units", 2016 (BPE).
* Kingma and Ba, "Adam", 2015; Loshchilov and Hutter, "Decoupled Weight Decay
  Regularization", 2019 (AdamW).
* Radford et al., "Language Models are Unsupervised Multitask Learners", 2019
  (residual-projection initialisation scaled by depth; tied embeddings).
* Eldan and Li, "TinyStories: How Small Can Language Models Be and Still Speak
  Coherent English?", 2023 (the corpus and the size regime).
* Jacob et al., "Quantization and Training of Neural Networks for Efficient
  Integer-Arithmetic-Only Inference", 2018 (per-channel int8, integer rescaling).

## 10. Corpus and licence

TinyStories V2 (GPT-4 generated), `roneneldan/TinyStories` on Hugging Face at
commit `f54c09fd23315a6f9c86f9dc80f725de7d8f9c64`: all of
`TinyStoriesV2-GPT4-valid.txt` (22.5 MB, sha256 `6874bae9…585d`, held out)
and the first 75,000,000 bytes of `TinyStoriesV2-GPT4-train.txt` (sha256 of that
range `7082fa92…663c`, cut after the last complete story). Licence
**CDLA-Sharing-1.0** (Community Data License Agreement – Sharing 1.0), a
share-alike licence on the *data*. No corpus text is committed; `tools/llm/fetch`
downloads it into `third_party/tinystories` (never committed). The model weights
are a "Result" of "Computational Use" of the data in the licence's own terms;
the licence's share-alike obligations attach to the Data and its modifications,
not to Results. `make -C user/llm weights`
(CPU, C trainer) or `make -C user/llm weights-gpu` (GPU, §4b) regenerates the
weights from the corpus, so committing them is a convenience, not a necessity.
The GPU runs also used the whole training file (2.23 GB, downloaded only inside
the training container, deleted when training is over).
