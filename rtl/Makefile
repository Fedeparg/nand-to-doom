# The chip. `check` elaborates every module and compares both simulators on the small ones.
ROOT  := $(shell git rev-parse --show-toplevel)
B     := $(ROOT)/build/rtl
DK    := $(ROOT)/tools/dk
CROSS := riscv32-unknown-elf-
PROGS := $(B)/hello.elf $(B)/devices.elf
GCC   := $(DK) $(CROSS)gcc -march=rv32ima_zicsr_zifencei -mabi=ilp32 -nostdlib -static -T tests/link.ld

.PHONY: all progs clean
all: progs
progs: $(PROGS)

$(B)/hello.elf: tests/hello.S tests/link.ld
	@mkdir -p $(B)
	$(GCC) -o $@ $<
$(B)/devices.elf: tests/devices.c tests/start.s tests/link.ld ../include/n2d/defs.h
	@mkdir -p $(B)
	$(GCC) -O1 -ffreestanding -Wall -o $@ tests/start.s tests/devices.c

clean:
	rm -rf $(B)
