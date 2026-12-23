# ncc, the compiler driver (host build).
TOP := $(abspath ../..)
BIN := $(TOP)/build/host/bin
CC ?= gcc
CFLAGS ?= -O2 -g
STRICT := -std=c99 -pedantic -Wall -Wextra -Werror

.PHONY: all check test clean
all: $(BIN)/ncc

$(BIN)/ncc: ncc.c
	@mkdir -p $(BIN)
	$(CC) $(STRICT) $(CFLAGS) -o $@ $<

check test: all
	@$(MAKE) --no-print-directory -C ../cpp all
	@$(MAKE) --no-print-directory -C ../ncc1 all
	tests/check.sh $(BIN)
clean:
	rm -f $(BIN)/ncc
