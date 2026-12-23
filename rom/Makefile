# Boot ROM: $(TDIR)/rom.bin. Same toolchain variables as kernel/Makefile.
TOP := ..
include ../mk/toolchain.mk
.DEFAULT_GOAL := all
.PHONY: all check test clean

ifneq ($(TC_CONTAINER),)
all check test clean:
	$(TOP)/tools/dk make -C $(CURDIR) $(filter-out EMU=%,$(MAKEOVERRIDES)) TOOLCHAIN=gnu $@
else

CC := $(if $(filter default,$(origin CC)),$(TC_CC),$(CC))
AS := $(if $(filter default,$(origin AS)),$(CC),$(AS))
LD := $(if $(filter default,$(origin LD)),$(TC_LD),$(LD))
OUT ?= $(TDIR)
ROUT := $(OUT)/rom
HOUT ?= $(TC_HBIN)
ARCHFLAGS ?= -march=rv32ima_zicsr_zifencei -mabi=ilp32 -mno-relax -msmall-data-limit=0 -fno-reorder-functions
CFLAGS := $(ARCHFLAGS) -std=c99 -pedantic -Wall -Wextra -Werror -ffreestanding -nostdlib -nostdinc -fno-builtin \
	-fno-tree-loop-distribute-patterns $(or $(TC_OPT),-O2) -I$(TOP)/include
# These are for GNU ld only; our own linker needs none of them.
ifneq ($(findstring $(CROSS),$(LD)),)
LDFLAGS ?= -m elf32lriscv -n --no-warn-rwx-segments
endif

all: $(OUT)/rom.bin
$(ROUT) $(HOUT):
	mkdir -p $@
$(ROUT)/start.o: start.S $(TC_DEPS) | $(ROUT)
	$(AS) $(ARCHFLAGS) -I$(TOP)/include -c $< -o $@
$(ROUT)/rom.o: rom.c $(TOP)/include/n2d/defs.h $(TC_DEPS) | $(ROUT)
	$(CC) $(CFLAGS) -c $< -o $@
$(ROUT)/rom.elf: $(ROUT)/start.o $(ROUT)/rom.o
	$(LD) $(LDFLAGS) -Ttext=0x1000 -e _start -o $@ $^
$(HOUT)/elf2bin: $(TOP)/kernel/tools/elf2bin.c | $(HOUT)
	$(HOSTCC) -std=c99 -pedantic -Wall -Wextra -Werror -O2 -static $< -o $@
$(OUT)/rom.bin: $(ROUT)/rom.elf $(HOUT)/elf2bin
	$(HOUT)/elf2bin 0x1000 0x10000 $< $@
check: all
	@test $$(wc -c < $(OUT)/rom.bin) -gt 100
test: check
clean:
	rm -rf $(ROUT) $(OUT)/rom.bin

endif
