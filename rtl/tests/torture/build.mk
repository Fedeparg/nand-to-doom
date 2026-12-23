# Inside the container: make -f build.mk OUT=<dir with t*.S from gen.py>
HERE := $(dir $(lastword $(MAKEFILE_LIST)))
.PHONY: all
all: $(patsubst %.S,%.elf,$(wildcard $(OUT)/t*.S))
$(OUT)/%.elf: $(OUT)/%.S $(HERE)handler.S
	@riscv32-unknown-elf-gcc -march=rv32ima_zicsr_zifencei -mabi=ilp32 -nostdlib -static -I$(HERE) \
	  -T $(HERE)../link.ld -Wl,--no-warn-rwx-segments -o $@ $<
