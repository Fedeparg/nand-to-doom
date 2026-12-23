TOP := ../..
OUT := $(TOP)/build/host/bin
CC ?= cc
CFLAGS ?= -O2
STRICT := -std=c99 -pedantic -Wall -Wextra -Werror

.PHONY: all check test
all: $(OUT)/nld

$(OUT)/nld: nld.c input.c layout.c nld.h ../as/util.h ../as/elf.h ../ar/arfmt.h
	@mkdir -p $(OUT)
	$(CC) $(STRICT) $(CFLAGS) -o $@ nld.c input.c layout.c

check: all
	$(MAKE) -s -C ../as all
	$(MAKE) -s -C ../ar all
	tests/check.sh $(abspath $(OUT))

test: check
	cd $(TOP) && $${DK:-tools/dk} cc/ld/tests/interop.sh
