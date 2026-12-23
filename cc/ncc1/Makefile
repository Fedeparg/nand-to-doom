# ncc1, the compiler proper. Host build; see cc/tests for the test runners.
TOP := $(abspath ../..)
BIN := $(TOP)/build/host/bin
OBJ := $(TOP)/build/host/obj/ncc1
CC ?= gcc
CFLAGS ?= -O2 -g
STRICT := -std=c99 -pedantic -Wall -Wextra -Werror
SRCS := main.c util.c lex.c fp.c type.c expr.c builtin.c complex.c init.c decl.c stmt.c ir.c irgen.c opt.c optcfg.c optssa.c \
        optval.c optfold.c optmem.c optloop.c optbase.c \
        optslot.c optinline.c opt64.c legal.c isel.c regalloc.c post.c emit.c
OBJS := $(SRCS:%.c=$(OBJ)/%.o)

.PHONY: all check test clean
all: $(BIN)/ncc1

$(BIN)/ncc1: $(OBJS)
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -o $@ $(OBJS)

$(OBJ)/%.o: %.c ncc1.h mach.h opt.h
	@mkdir -p $(OBJ)
	$(CC) $(STRICT) $(CFLAGS) -c -o $@ $<

check: all
	@$(MAKE) --no-print-directory -C ../tests check

test: all
	@$(MAKE) --no-print-directory -C ../tests test

clean:
	rm -rf $(OBJ) $(BIN)/ncc1
