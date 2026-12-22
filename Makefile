# Top-level entry points. Heavy targets must be invoked as `tools/heavy timeout N make <target>`
# by the caller; nothing in here calls tools/heavy.
SUBDIRS := cc libc rom kernel fs net user desktop ports/doom rtl web tests
ACTIVE  := $(foreach d,$(SUBDIRS),$(if $(wildcard $(d)/Makefile),$(d)))

.PHONY: all check test gen clean $(ACTIVE)
all: gen
	@for d in $(ACTIVE); do $(MAKE) -C $$d all || exit 1; done
	@if ls crates/*/Cargo.toml >/dev/null 2>&1; then cargo build --release --workspace; fi

gen:
	@tools/gendefs

check:
	@tools/gendefs --check
	@for d in $(ACTIVE); do echo "== check $$d"; $(MAKE) -C $$d check || exit 1; done
	@cargo test --workspace --release -q

test: check
	@for d in $(ACTIVE); do echo "== test $$d"; $(MAKE) -C $$d test || exit 1; done

clean:
	rm -rf build
