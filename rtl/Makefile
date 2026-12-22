# The chip. `check` elaborates every module and compares both simulators on the small ones.
ROOT  := $(shell git rev-parse --show-toplevel)
B     := $(ROOT)/build/rtl
DK    := $(ROOT)/tools/dk
CROSS := riscv32-unknown-elf-
PROGS := $(patsubst tests/%.S,$(B)/%.elf,$(wildcard tests/*.S))

.PHONY: all check test progs clean
all: progs
progs: $(PROGS)

$(B)/%.elf: tests/%.S tests/link.ld
	@mkdir -p $(B)
	$(DK) $(CROSS)gcc -march=rv32ima_zicsr_zifencei -mabi=ilp32 -nostdlib -static -T tests/link.ld -o $@ $<
