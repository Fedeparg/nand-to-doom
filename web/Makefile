# Static page + WebAssembly emulator, assembled in web/dist/. Cargo is heavy: callers run this
# through tools/heavy.
ROOT   := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
WEB    := $(ROOT)/web
DIST   := $(WEB)/dist
WASM   := $(ROOT)/target/wasm32-unknown-unknown/release/n2d_emu.wasm

.PHONY: all wasm check test clean
all: wasm
	@mkdir -p $(DIST)/js
	@cp $(wildcard $(WEB)/*.html $(WEB)/*.css $(WEB)/*.png) $(DIST)/
	@cp $(WEB)/js/*.js $(DIST)/js/
	@cp $(WASM) $(DIST)/

wasm:
	cd $(ROOT) && CARGO_PROFILE_RELEASE_DEBUG=0 CARGO_PROFILE_RELEASE_STRIP=debuginfo \
	  cargo build --release --lib -p n2d-emu --target wasm32-unknown-unknown

# Every function named in the contract is exported, and nothing has to be imported.
check: all
	python3 -I $(WEB)/test/check_exports.py $(DIST)/n2d_emu.wasm $(ROOT)/docs/contracts/WASM.md

test: check
	$(WEB)/test/run

clean:
	rm -rf $(DIST)
