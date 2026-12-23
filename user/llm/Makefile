# The small language model: /bin/llm (docs/LLM.md).
#
#   all      host tools (build/llm), the integer model build/llm/stories.q8 made from
#            the committed float weights, and the program for the machine
#            (build/target/obj/llm/llm, compiled by our ncc -O2)
#   install  llm and its model into $(ROOTFS) (build/target/root): /bin/llm and
#            /usr/share/llm/stories.q8
#   check    tests/llm/run check (< 2 min): tokenizer round trip, gradient check,
#            resume = uninterrupted training, float vs integer inference on our own
#            text, host vs machine (n2d-emu) token streams
#   test     tests/llm/run test: check, plus perplexity on the held-out corpus and
#            a run on our kernel
#   weights  the whole training pipeline: corpus (tools/llm/fetch), BPE, tokens,
#            training, export to $(WEIGHTS). Training runs in chunks of at most
#            TRAIN_BUDGET seconds that resume from build/llm/stories.ckpt: run
#            `tools/heavy timeout 1500 make -C user/llm weights` again until it
#            prints "done" (exit status 3 = paused, run again).
# Nothing here calls tools/heavy: wrap heavy targets in it.
SHELL := /bin/bash
TOP := $(abspath ../..)
B := $(TOP)/build/llm
TOBJ := $(TOP)/build/target/obj/llm
ROOTFS ?= $(TOP)/build/target/root
EMU ?= $(or $(N2D_EMU),$(TOP)/target/release/n2d-emu)
HOSTCC ?= gcc
BIN := $(TOP)/build/host/bin
NCC := $(BIN)/ncc
NCCFLAGS ?= -O2
SYSROOT := $(TOP)/build/target/lib
WEIGHTS := weights/stories.f16
.DEFAULT_GOAL := all
.PHONY: vocab weights-gpu weights-gpu-get all host target install check test weights clean

W := -std=c99 -pedantic -Wall -Wextra -Werror -funsigned-char -D_POSIX_C_SOURCE=200809L
SAN := -fsanitize=address,undefined -fno-sanitize-recover=all
ENGINE := lm.c tok.c
HDRS := lm.h tok.h
THDRS := $(wildcard $(TOP)/tools/llm/*.h)

HOSTPROGS := $(B)/bpe $(B)/encode $(B)/train $(B)/train-double $(B)/quant $(B)/lmeval $(B)/llm-host \
	$(B)/toktest
all: host target $(B)/stories.q8
host: $(HOSTPROGS)

$(B):
	mkdir -p $@
$(B)/bpe: $(TOP)/tools/llm/bpe.c tok.c $(HDRS) $(THDRS) | $(B)
	$(HOSTCC) $(W) -O2 -o $@ $(TOP)/tools/llm/bpe.c tok.c
$(B)/encode: $(TOP)/tools/llm/encode.c tok.c $(HDRS) $(THDRS) | $(B)
	$(HOSTCC) $(W) -O2 -o $@ $(TOP)/tools/llm/encode.c tok.c
# The trainer: host only (threads, vector instructions); x86-64-v3 = AVX2 + FMA.
# The float results depend on these flags: keep them fixed (docs/LLM.md §4).
TRAINFLAGS ?= -O3 -march=x86-64-v3 -ffp-contract=fast
$(B)/train: $(TOP)/tools/llm/train.c $(THDRS) | $(B)
	$(HOSTCC) $(W) $(TRAINFLAGS) -o $@ $< -lm -lpthread
$(B)/train-double: $(TOP)/tools/llm/train.c $(THDRS) | $(B)
	$(HOSTCC) $(W) -O2 -DREAL=double -o $@ $< -lm -lpthread
$(B)/quant: $(TOP)/tools/llm/quant.c $(THDRS) | $(B)
	$(HOSTCC) $(W) -O2 -o $@ $< -lm
$(B)/lmeval: $(TOP)/tools/llm/lmeval.c $(ENGINE) $(HDRS) $(THDRS) | $(B)
	$(HOSTCC) $(W) -O2 -o $@ $(TOP)/tools/llm/lmeval.c $(ENGINE) -lm
$(B)/toktest: $(TOP)/tests/llm/toktest.c tok.c $(HDRS) $(THDRS) | $(B)
	$(HOSTCC) $(W) -O1 -g $(SAN) -o $@ $(TOP)/tests/llm/toktest.c tok.c
# the machine's program, built for the host: the reference of the bit-identical test
$(B)/llm-host: llm.c $(ENGINE) $(HDRS) | $(B)
	$(HOSTCC) $(W) -O1 -g $(SAN) -o $@ llm.c $(ENGINE)

$(B)/stories.q8: $(WEIGHTS) $(B)/quant
	$(B)/quant $(WEIGHTS) $@

# ---- the machine's program, with our toolchain ----
target: $(TOBJ)/llm
$(NCC):
	$(MAKE) -C $(TOP)/cc all
# our libc, compiled by ncc, unless a libc is there already (any toolchain: same ABI)
$(SYSROOT)/libc.a: | $(NCC)
	$(MAKE) -C $(TOP)/libc all CC=$(NCC) AS=$(BIN)/nas ASFLAGS= AR=$(BIN)/nar GCCFLAGS=
$(TOBJ)/llm: llm.c $(ENGINE) $(HDRS) | $(NCC) $(SYSROOT)/libc.a
	@mkdir -p $(@D)
	NCC_TOOLCHAIN=n2d $(NCC) $(NCCFLAGS) -o $@ llm.c $(ENGINE)

install: $(TOBJ)/llm $(B)/stories.q8
	mkdir -p $(ROOTFS)/bin $(ROOTFS)/usr/share/llm
	cp $(TOBJ)/llm $(ROOTFS)/bin/llm
	cp $(B)/stories.q8 $(ROOTFS)/usr/share/llm/stories.q8
	cp weights/PROVENANCE.md $(ROOTFS)/usr/share/llm/PROVENANCE.md

check: all
	B=$(B) TOBJ=$(TOBJ) EMU=$(EMU) $(TOP)/tests/llm/run check
test: all
	B=$(B) TOBJ=$(TOBJ) EMU=$(EMU) $(TOP)/tests/llm/run test

# ---- training (docs/LLM.md §4); every number here is part of the provenance ----
GITDIR := $(shell git rev-parse --path-format=absolute --git-common-dir 2>/dev/null)
CORPUS ?= $(or $(N2D_THIRD_PARTY),$(patsubst %/,%,$(dir $(GITDIR)))/third_party)/tinystories
VOCAB_SIZE := 2048
MODEL := -V $(VOCAB_SIZE) -d 128 -L 6 -H 4 -F 384 -T 256
HYPER := -B 32 -steps 6000 -warmup 300 -lr 2e-3 -wd 0.1 -seed 1 -threads 2
TRAIN_BUDGET ?= 1380
# The committed weights come from the GPU (docs/LLM.md §4b, DECISIONS.md #21):
#   make vocab; tools/llm/nas-train setup; make weights-gpu   (queues the run, ~15 min)
#   make weights-gpu-get                                       (when it is done)
GPU_RUN := m160
GPU_ARGS := --d 160 --L 6 --H 5 --F 448 --T 256 --B 64 --steps 30000 --warmup 500 --lr 2e-3 --wd 0.1 --seed 1
vocab: $(B)/bpe
	$(TOP)/tools/llm/fetch
	test -f $(B)/vocab.bin || $(B)/bpe -v $(VOCAB_SIZE) -o $(B)/vocab.bin $(CORPUS)/train.txt
weights-gpu:
	$(TOP)/tools/llm/nas-train launch $(GPU_RUN) $(GPU_ARGS)
weights-gpu-get:
	$(TOP)/tools/llm/nas-train get $(GPU_RUN)
	cp $(B)/gpu/$(GPU_RUN)/model.f16 $(WEIGHTS)
# The same architecture family with the C reference trainer on the CPU (slow:
# 2 threads give ~5,000 tokens/s; run it in tools/heavy chunks until it says done)
weights: vocab $(B)/encode $(B)/train
	test -f $(B)/train.tok || $(B)/encode $(B)/vocab.bin $(CORPUS)/train.txt $(B)/train.tok
	test -f $(B)/valid.tok || $(B)/encode $(B)/vocab.bin $(CORPUS)/valid.txt $(B)/valid.tok
	$(B)/train -ckpt $(B)/stories.ckpt -data $(B)/train.tok -valid $(B)/valid.tok \
		$(MODEL) $(HYPER) -time $(TRAIN_BUDGET) -eval-every 500 -eval-seqs 128 \
		2>&1 | tee -a $(B)/train.log; exit $${PIPESTATUS[0]}
	$(B)/train -ckpt $(B)/stories.ckpt -export $(WEIGHTS) -vocab $(B)/vocab.bin
	@echo "weights: done, $(WEIGHTS) written"

clean:
	rm -f $(HOSTPROGS) $(B)/stories.q8 $(TOBJ)/llm
