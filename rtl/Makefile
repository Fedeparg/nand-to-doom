# The chip. The caller wraps these in `tools/heavy timeout N make -C rtl ...`.
#   check  every module elaborates, both simulators agree on every module, bare-metal programs in
#          lock-step with the emulator on both simulators, random programs with and without a slow RAM
#   emu-diff  the random programs of tests/emu-diff (made for the comparison with QEMU) in lock-step: SEEDS=100
#   torture   our own random programs, with damaged page tables and external interrupts: SEEDS=100
#   seeded    puts known bugs into copies of the chip and checks that the runs above notice
#   test   check, riscv-tests (all on `fast`, a sample on `gate`), random programs, long equivalence runs, seeded
#   stats  gate and flip-flop counts
# Build output goes to build/rtl.
TOP    := ..
B      := $(TOP)/build/rtl
DK     := $(TOP)/tools/dk
CARGO  := $(TOP)/target/release
NHDL   := $(CARGO)/nhdl
CHIP   := $(CARGO)/n2d-chip
SUITE  := $(CARGO)/riscv-tests
GCC    := $(DK) riscv32-unknown-elf-gcc -march=rv32ima_zicsr_zifencei -mabi=ilp32 -nostdlib -static \
          -T tests/link.ld -Wl,--no-warn-rwx-segments
MAIN   := $(shell dirname "$$(git rev-parse --path-format=absolute --git-common-dir)")
RISCV_TESTS ?= $(firstword $(wildcard $(TOP)/third_party/riscv-tests $(MAIN)/third_party/riscv-tests))
SEEDS  ?= 100
CYCLES ?= 2000

MODULES := core/decode:Decoder core/alu:Alu core/alu:BranchUnit core/alu:AmoAlu core/muldiv:MulDiv \
  core/csr:CsrFile core/mmu:Tlb core/core:Core soc/clint:Clint soc/plic:Plic soc/fifo:Queue soc/uart:Uart \
  soc/sysregs:Finisher soc/sysregs:SysInfo soc/blk:Blk soc/audio:Audio soc/fbctl:FbCtl soc/input:Input soc/net:Net \
  soc/memory:MemMacro soc/memory:Rom soc/memory:Cache soc/memory:MainMemory:LATENCY=5 \
  soc/memory:MainMemory:LATENCY=1:LINES=16 machine:Machine machine:Machine:RAM_LATENCY=7:CACHE_LINES=16 \
  machine:Machine:RAM_LATENCY=10

.PHONY: all check test tools equiv programs riscv-tests emu-diff emu-diff-quick torture seeded stats
all: $(B)/hello.elf $(B)/devices.elf $(B)/disk.img

$(B)/hello.elf: tests/hello.S tests/link.ld
	@mkdir -p $(B)
	$(GCC) -o $@ $<
$(B)/devices.elf: tests/devices.c tests/start.s tests/link.ld $(TOP)/include/n2d/defs.h
	@mkdir -p $(B)
	$(GCC) -O1 -ffreestanding -Wall -o $@ tests/start.s tests/devices.c
$(B)/disk.img: tests/mkpattern.py
	@mkdir -p $(B)
	python3 $< $@

tools:
	@cargo build -q --release -p n2d-hdl -p chip-tb

equiv: tools
	@bash tests/equiv.sh $(NHDL) $(CYCLES) $(MODULES)

programs: tools all
	$(CHIP) --lockstep $(B)/hello.elf
	$(CHIP) --lockstep --gate --ram 1024 $(B)/hello.elf
	$(CHIP) --lockstep --gate --ram 1024 --latency 6 --cache-lines 16 $(B)/hello.elf
	$(CHIP) --lockstep --disk $(B)/disk.img --events tests/devices.events $(B)/devices.elf
	$(CHIP) --lockstep --latency 6 --disk $(B)/disk.img --events tests/devices.events $(B)/devices.elf

check: equiv programs emu-diff-quick

# $(call emu_diff,DIR,SEEDS): generates, assembles and runs in lock-step; every program must halt.
define emu_diff
	@rm -rf $(1) && mkdir -p $(1)
	@for s in $(2); do python3 -I $(TOP)/tests/emu-diff/gen.py $$s 1 $(1); done
	@cp $(TOP)/tests/emu-diff/directed/*.S $(1)/
	@$(DK) make -s -j3 -f $(TOP)/tests/emu-diff/build.mk OUT=$(abspath $(1)) \
	  $(addprefix $(abspath $(1))/,$(addsuffix .elf,$(addprefix r,$(2)) $(basename $(notdir $(wildcard $(TOP)/tests/emu-diff/directed/*.S)))))
	$(SUITE) $(1) --halt --tally --max-cycles 20000000
endef
# Programs that a chip following page-table pointers with D, A or U set gets wrong.
EMU_DIFF_QUICK := 1 2 5 6 9 11 12 13
emu-diff-quick: tools
	$(call emu_diff,$(B)/emu-diff-quick,$(EMU_DIFF_QUICK))
	$(SUITE) $(B)/emu-diff-quick --halt --latency 7 --max-cycles 20000000
emu-diff: tools
	$(call emu_diff,$(B)/emu-diff,$(shell seq 1 $(SEEDS)))
	$(SUITE) $(B)/emu-diff --halt --latency 1 --max-cycles 20000000
	$(SUITE) $(B)/emu-diff --halt --latency 30 --max-cycles 40000000

riscv-tests: tools
	@mkdir -p $(B)/riscv-tests
	@$(DK) make -s -j3 -f $(TOP)/tests/riscv-tests/build.mk SRC=$(RISCV_TESTS) OUT=$(abspath $(B))/riscv-tests
	$(SUITE) $(B)/riscv-tests --exclude $(TOP)/tests/riscv-tests/exclude.txt
	$(SUITE) $(B)/riscv-tests --exclude $(TOP)/tests/riscv-tests/exclude.txt --latency 10 --every 5
	$(SUITE) $(B)/riscv-tests --exclude $(TOP)/tests/riscv-tests/exclude.txt --gate --every 3 --max-cycles 60000

torture: tools
	@python3 tests/torture/gen.py 1 $(SEEDS) $(B)/torture
	@$(DK) make -s -j3 -f tests/torture/build.mk OUT=$(abspath $(B))/torture
	$(SUITE) $(B)/torture --halt --tally --timebase 1000000 --max-cycles 8000000
	$(SUITE) $(B)/torture --max-cycles 24000000 --latency 7 --every 4

seeded: programs emu-diff-quick
	python3 tests/seeded.py

test: check riscv-tests emu-diff torture seeded
	@$(MAKE) equiv CYCLES=20000

stats: tools
	@$(NHDL) stats core/core.nhdl --top Core
	@$(NHDL) stats machine.nhdl --top Machine
