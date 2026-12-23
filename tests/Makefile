# Cross-layer tests. `check` is quick (no Chrome, nothing built); `test` builds the demo image and
# runs the browser tests and the suite runners. Heavy: tools/heavy timeout 2000 make -C tests test
ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
EMU  := $(ROOT)/target/release/n2d-emu

.PHONY: all check test e2e report

all:

check:
	@python3 -I -c 'import sys; [compile(open(f).read(), f, "exec") for f in sys.argv[1:]]' \
		$(ROOT)/tests/e2e/run $(ROOT)/tests/e2e/doom $(ROOT)/tests/e2e/desktop $(ROOT)/web/test/chrome.py \
		$(ROOT)/tests/suites/run $(ROOT)/tests/suites/report $(ROOT)/tests/suites/suites.py \
		$(ROOT)/tests/suites/archtest/run.py $(ROOT)/tests/selfhost/run
	@for f in $(ROOT)/tools/demo/*; do bash -n $$f || exit 1; done
	@echo "tests: scripts parse"

# Regenerate docs/SUITES.md from recorded results (tests/suites/run records them).
report:
	$(ROOT)/tests/suites/report

e2e:
	$(MAKE) -C $(ROOT) image
	$(MAKE) -C $(ROOT)/ports/doom all
	python3 -I $(ROOT)/tests/e2e/run
	python3 -I $(ROOT)/tests/e2e/doom
	python3 -I $(ROOT)/tests/e2e/desktop

test: check e2e
	$(if $(wildcard $(ROOT)/tests/riscv-tests/run),$(ROOT)/tests/riscv-tests/run)
	$(MAKE) -C $(ROOT)/tests/emu-diff test
ifeq ($(KERNEL_DONE),)
	$(if $(wildcard $(ROOT)/tests/kernel/run.py),$(MAKE) -C $(ROOT)/kernel check EMU=$(EMU))
endif
