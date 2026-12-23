# Top-level entry points. Heavy targets must be invoked as `tools/heavy timeout N make <target>`
# by the caller; nothing in here calls tools/heavy.
# TOOLCHAIN=n2d|gnu: who compiles for the target, in every directory (mk/toolchain.mk).
include mk/toolchain.mk
SUBDIRS := cc libc rom kernel fs net user desktop ports/doom rtl web tests
ACTIVE  := $(foreach d,$(SUBDIRS),$(if $(wildcard $(d)/Makefile),$(d)))

PORT ?= 8000
DEMO := build/demo

.PHONY: all check test compare-toolchains skeleton gen clean image serve demo demo-native $(ACTIVE)
all: gen
	@for d in $(ACTIVE); do $(MAKE) -C $$d all || exit 1; done
	@if ls crates/*/Cargo.toml >/dev/null 2>&1; then cargo build --release --workspace; fi

gen:
	@tools/gendefs

check:
	@tools/gendefs --check
	cargo build --release -p n2d-emu
	@for d in $(ACTIVE); do echo "== check $$d"; $(MAKE) -C $$d check || exit 1; done
	@cargo test --workspace --release -q

# KERNEL_DONE: tests/ need not repeat the kernel runner that `make -C kernel test` has just run.
test: check
	@for d in $(ACTIVE); do echo "== test $$d"; KERNEL_DONE=1 $(MAKE) -C $$d test || exit 1; done

# hello.c through every layer: compiler, libc, kernel, emulator, browser and circuit.
skeleton: gen
	cargo build --release -p n2d-emu -p chip-tb
	$(MAKE) -C web all
	tests/skeleton/run

# The same sources built by both toolchains must behave the same.
compare-toolchains:
	tests/toolchains/run

# The demo. `image` is heavy (tools/heavy timeout 900 make image); `serve` is light and runs until
# interrupted, so never put it, or `demo`, under tools/heavy: it would keep the lock for ever.
# One step after another, to stay within the memory cap of tools/heavy.
image:
	$(MAKE) -C kernel all
	$(MAKE) -C web all
	$(MAKE) -C fs all
	$(MAKE) -C user all
	$(MAKE) -C desktop install
	$(MAKE) -C ports/doom install
	cargo build --release -p n2d-emu
	N2D_TDIR=$(TDIR) tools/demo/mkimage $(DEMO)

serve:
	@test -f $(DEMO)/disk.img || { echo "no demo image: run 'make image' first"; exit 1; }
	python3 -I tools/serve $(DEMO) $(PORT)

demo: image
	@$(MAKE) --no-print-directory serve

demo-native: image
	tools/demo/run-native $(DEMO)

clean:
	rm -rf build
