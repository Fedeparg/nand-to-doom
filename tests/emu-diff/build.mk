# Runs inside the toolchain container (see `run`): make -f build.mk OUT=dir
# Assembles every OUT/*.S and records what QEMU prints for it in OUT/*.qemu.
HERE := $(dir $(lastword $(MAKEFILE_LIST)))
SRC  := $(wildcard $(OUT)/*.S)
CC   := riscv64-unknown-elf-gcc -march=rv32ima_zicsr_zifencei -mabi=ilp32 -nostdlib -static -Wa,-mno-arch-attr \
        -Wl,--no-warn-rwx-segments,--no-relax -I$(HERE) -T$(HERE)link.ld
# Our machine: IMA only, no hardware update of A and D.
CPU  := rv32,pmp=off,sstc=on,c=off,zca=off,zcf=off,zcd=off,f=off,d=off,zfa=off,zba=off,zbb=off,zbc=off,zbs=off$\
        ,zawrs=off,zicbom=off,zicbop=off,zicboz=off,h=off,svadu=off,svade=on
QEMU := timeout 20 qemu-system-riscv32 -M virt -cpu $(CPU) -m 128M -bios none -display none -monitor none -serial stdio

.PHONY: all
all: $(SRC:.S=.qemu)
$(OUT)/%.elf: $(OUT)/%.S $(HERE)rt.S $(HERE)layout.h $(HERE)link.ld
	@$(CC) $(HERE)rt.S $< -o $@
$(OUT)/%.qemu: $(OUT)/%.elf
	@$(QEMU) -kernel $< </dev/null >$@ 2>$@.err; echo "exit $$?" >>$@
.PRECIOUS: $(OUT)/%.elf
