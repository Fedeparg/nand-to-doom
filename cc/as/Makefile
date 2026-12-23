TOP := ../..
OUT := $(TOP)/build/host/bin
CC ?= cc
CFLAGS ?= -O2
STRICT := -std=c99 -pedantic -Wall -Wextra -Werror

.PHONY: all check test
all: $(OUT)/nas $(OUT)/ndis

$(OUT)/nas: nas.c expr.c insn.c obj.c isa.c nas.h isa.h util.h elf.h
	@mkdir -p $(OUT)
	$(CC) $(STRICT) $(CFLAGS) -o $@ nas.c expr.c insn.c obj.c isa.c

$(OUT)/ndis: ndis.c isa.c isa.h util.h elf.h
	@mkdir -p $(OUT)
	$(CC) $(STRICT) $(CFLAGS) -o $@ ndis.c isa.c

check: all
	tests/check.sh $(abspath $(OUT))

test: check
	tests/fuzz.py
	cd $(TOP) && $${DK:-tools/dk} cc/as/tests/encoding.sh
	cd $(TOP) && $${DK:-tools/dk} cc/as/tests/selfhost.sh
