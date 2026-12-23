TOP := ../..
OUT := $(TOP)/build/host/bin
CC ?= cc
CFLAGS ?= -O2
STRICT := -std=c99 -pedantic -Wall -Wextra -Werror

.PHONY: all check test
all: $(OUT)/nar $(OUT)/nnm

$(OUT)/nar: nar.c arfmt.h ../as/util.h ../as/elf.h
	@mkdir -p $(OUT)
	$(CC) $(STRICT) $(CFLAGS) -o $@ nar.c

$(OUT)/nnm: nnm.c arfmt.h ../as/util.h ../as/elf.h
	@mkdir -p $(OUT)
	$(CC) $(STRICT) $(CFLAGS) -o $@ nnm.c

check: all
	$(MAKE) -s -C ../as all
	tests/check.sh $(abspath $(OUT))

test: check
