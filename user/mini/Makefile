# Throw-away test programs for the kernel (raw system calls, no libc).
# Same toolchain variables as kernel/Makefile.
TOP := ../..
include ../../mk/toolchain.mk
.DEFAULT_GOAL := all
.PHONY: all check test clean

ifneq ($(TC_CONTAINER),)
all check test clean:
	$(TOP)/tools/dk make -C $(CURDIR) $(filter-out EMU=%,$(MAKEOVERRIDES)) TOOLCHAIN=gnu $@
else

CC := $(if $(filter default,$(origin CC)),$(TC_CC),$(CC))
AS := $(if $(filter default,$(origin AS)),$(CC),$(AS))
LD := $(if $(filter default,$(origin LD)),$(TC_LD),$(LD))
OPT ?= $(or $(TC_OPT),-O2)
OUT ?= $(TDIR)/mini
ARCHFLAGS ?= -march=rv32ima_zicsr_zifencei -mabi=ilp32 -mno-relax -msmall-data-limit=0 -fno-reorder-functions
CFLAGS := $(ARCHFLAGS) -std=c99 -pedantic -Wall -Wextra -Werror -ffreestanding -nostdlib -nostdinc -fno-builtin $(OPT) -I$(TOP)/include
# These are for GNU ld only; our own linker needs none of them.
ifneq ($(findstring $(CROSS),$(LD)),)
LDFLAGS ?= -m elf32lriscv -z separate-code
endif
PROGS := init sh echo cat ls hello ktest ttytest intest nettest fuzz
LIB := $(addprefix $(OUT)/,start.o lib.o fmt.o util.o string.o)

all: $(addprefix $(OUT)/,$(PROGS))
check test: all
$(OUT):
	mkdir -p $@
$(OUT)/%.o: %.c mini.h $(TC_DEPS) | $(OUT)
	$(CC) $(CFLAGS) -c $< -o $@
$(OUT)/%.o: %.S $(TC_DEPS) | $(OUT)
	$(AS) $(ARCHFLAGS) -I$(TOP)/include -c $< -o $@
$(OUT)/%.o: $(TOP)/kernel/%.c $(TC_DEPS) | $(OUT)
	$(CC) $(CFLAGS) -c $< -o $@
$(OUT)/%.o: $(TOP)/kernel/%.S $(TC_DEPS) | $(OUT)
	$(AS) $(ARCHFLAGS) -I$(TOP)/include -c $< -o $@
$(OUT)/%: $(OUT)/%.o $(LIB)
	$(LD) $(LDFLAGS) -Ttext=0x10000 -e _start -o $@ $(LIB) $<
$(OUT)/ktest $(OUT)/fuzz: $(OUT)/%: $(OUT)/%.o $(OUT)/kasm.o $(LIB)
	$(LD) $(LDFLAGS) -Ttext=0x10000 -e _start -o $@ $(LIB) $< $(OUT)/kasm.o
.SECONDARY:
clean:
	rm -rf $(OUT)

endif
