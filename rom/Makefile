# Boot ROM: build/target/rom.bin. Same toolchain variables as kernel/Makefile.
TOP := ..
CROSS ?= riscv64-unknown-elf-
.DEFAULT_GOAL := all
.PHONY: all check test clean

ifeq ($(shell command -v $(CROSS)gcc),)
all check test clean:
	$(TOP)/tools/dk make -C $(CURDIR) $(filter-out EMU=%,$(MAKEOVERRIDES)) $@
else

CC := $(if $(filter default,$(origin CC)),$(CROSS)gcc,$(CC))
AS := $(if $(filter default,$(origin AS)),$(CC),$(AS))
LD := $(if $(filter default,$(origin LD)),$(CROSS)ld,$(LD))
HOSTCC ?= gcc
OUT ?= $(TOP)/build/target
ROUT := $(OUT)/rom
HOUT ?= $(TOP)/build/host/bin
ARCHFLAGS ?= -march=rv32ima_zicsr_zifencei -mabi=ilp32 -mno-relax -msmall-data-limit=0 -fno-reorder-functions
CFLAGS := $(ARCHFLAGS) -std=c99 -pedantic -Wall -Wextra -Werror -ffreestanding -nostdlib -nostdinc -fno-builtin \
	-fno-tree-loop-distribute-patterns -O2 -I$(TOP)/include
# These are for GNU ld only; our own linker needs none of them.
ifneq ($(findstring $(CROSS),$(LD)),)
LDFLAGS ?= -m elf32lriscv -n --no-warn-rwx-segments
endif

all: $(OUT)/rom.bin
$(ROUT) $(HOUT):
	mkdir -p $@
$(ROUT)/start.o: start.S | $(ROUT)
	$(AS) $(ARCHFLAGS) -I$(TOP)/include -c $< -o $@
$(ROUT)/rom.o: rom.c $(TOP)/include/n2d/defs.h | $(ROUT)
	$(CC) $(CFLAGS) -c $< -o $@
$(ROUT)/rom.elf: $(ROUT)/start.o $(ROUT)/rom.o
	$(LD) $(LDFLAGS) -Ttext=0x1000 -e _start -o $@ $^
$(HOUT)/elf2bin: $(TOP)/kernel/tools/elf2bin.c | $(HOUT)
	$(HOSTCC) -std=c99 -pedantic -Wall -Wextra -Werror -O2 $< -o $@
$(OUT)/rom.bin: $(ROUT)/rom.elf $(HOUT)/elf2bin
	$(HOUT)/elf2bin 0x1000 0x10000 $< $@
check: all
	@test $$(wc -c < $(OUT)/rom.bin) -gt 100
test: check
clean:
	rm -rf $(ROUT) $(OUT)/rom.bin

endif
