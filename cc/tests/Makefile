# Compiler tests. "check" (seconds) is the merge gate; "test" adds the external
# suites and the full self-compile. Needs tools/dk; run through tools/heavy:
#   tools/heavy timeout 120 make -C cc/ncc1 check
TOP := $(abspath ../..)
FPTEST := $(TOP)/build/host/test/fptest
CC ?= gcc

.PHONY: all tools check test stress clean
all: tools
tools:
	@$(MAKE) --no-print-directory -C ../ncc1 all
	@$(MAKE) --no-print-directory -C ../driver all
	@for d in cpp as ar ld; do $(MAKE) --no-print-directory -C ../$$d all || exit 1; done

$(FPTEST): unit/fptest.c ../ncc1/fp.c ../ncc1/ncc1.h
	@mkdir -p $(dir $@)
	$(CC) -std=c99 -O2 -Wall -Wextra -I ../ncc1 -o $@ unit/fptest.c ../ncc1/fp.c -lm

check: tools $(FPTEST)
	$(FPTEST) 200000
	./run-regress
	NCC1_FLAGS=-regs=2 ./run-regress
	NCC_TOOLCHAIN=n2d ./run-regress
	NCC1_FLAGS=-O1 ./run-regress
	NCC1_FLAGS=-O2 ./run-regress
	NCC1_FLAGS="-O2 -regs=2" ./run-regress
	NCC1_FLAGS=-O1 ./run-hang
	NCC1_FLAGS=-O2 ./run-hang
	./run-errors --fuzz 200
	./run-abi 6
	NCC_TOOLCHAIN=n2d ./run-selfhost --quick
	NCC1_FLAGS=-O2 NCC_TOOLCHAIN=n2d ./run-selfhost --quick

test: check
	$(FPTEST) 5000000
	./run-c-testsuite
	./run-c-torture
	NCC1_FLAGS=-O1 ./run-c-testsuite
	NCC1_FLAGS=-O1 ./run-c-torture
	NCC1_FLAGS=-O2 ./run-c-testsuite
	NCC1_FLAGS=-O2 ./run-c-torture
	NCC_TOOLCHAIN=n2d ./run-c-torture
	./run-selfhost
	NCC_TOOLCHAIN=n2d ./run-selfhost
	NCC1_FLAGS=-O2 NCC_TOOLCHAIN=n2d ./run-selfhost
	./run-gen --validate 60

clean:
	rm -rf $(TOP)/build/cctest $(FPTEST)
