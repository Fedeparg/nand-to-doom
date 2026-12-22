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

$(FPTEST): unit/fptest.c ../ncc1/fp.c ../ncc1/util.c ../ncc1/ncc1.h
	@mkdir -p $(dir $@)
	$(CC) -std=c99 -O2 -Wall -Wextra -o $@ unit/fptest.c ../ncc1/fp.c ../ncc1/util.c -lm

check: tools $(FPTEST)
	$(FPTEST) 200000
	./run-regress
	NCC1_FLAGS=-regs=2 ./run-regress
	./run-errors
	./run-selfhost --quick

test: check
	$(FPTEST) 5000000
	./run-c-testsuite
	./run-c-torture --part 1/2
	./run-c-torture --part 2/2
	./run-selfhost

clean:
	rm -rf $(TOP)/build/cctest $(FPTEST)
