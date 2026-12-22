# ncpp, the C preprocessor. Heavy targets (test) are run by the caller as
# `tools/heavy timeout N make -C cc/cpp test`.
ROOT   := ../..
BUILD  := $(ROOT)/build/host
BIN    := $(BUILD)/bin/ncpp
CC     := gcc
CFLAGS := -std=c99 -pedantic -Wall -Wextra -Werror -O2 -g
SRCS   := main.c util.c lex.c macro.c expr.c directive.c output.c

.PHONY: all check test clean
all: $(BIN)

$(BIN): $(SRCS) ncpp.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $(SRCS)

check: $(BIN)
	python3 -I tests/run.py --ncpp $(abspath $(BIN)) --quick

test: $(BIN)
	python3 -I tests/run.py --ncpp $(abspath $(BIN))

clean:
	rm -f $(BIN)
