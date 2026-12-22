# The chip. The caller wraps these in `tools/heavy timeout N make -C rtl ...`.
#   check  every module elaborates, both simulators agree on every module, bare-metal programs in
#          lock-step with the emulator on both simulators
#   test   check, riscv-tests (all on `fast`, a sample on `gate`), random programs, long equivalence runs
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
  machine:MemMacro machine:Rom machine:Machine

.PHONY: all check test tools equiv programs riscv-tests torture stats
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
	@for m in $(MODULES); do echo "$$m"; \
	  $(NHDL) equiv $${m%%:*}.nhdl --top $${m##*:} --cycles $(CYCLES) || exit 1; done

programs: tools all
	$(CHIP) --lockstep $(B)/hello.elf
	$(CHIP) --lockstep --gate --ram 1024 $(B)/hello.elf
	$(CHIP) --lockstep --disk $(B)/disk.img --events tests/devices.events $(B)/devices.elf

check: equiv programs

riscv-tests: tools
	@mkdir -p $(B)/riscv-tests
	@$(DK) make -s -j3 -f $(TOP)/tests/riscv-tests/build.mk SRC=$(RISCV_TESTS) OUT=$(abspath $(B))/riscv-tests
	$(SUITE) $(B)/riscv-tests --exclude $(TOP)/tests/riscv-tests/exclude.txt
	$(SUITE) $(B)/riscv-tests --exclude $(TOP)/tests/riscv-tests/exclude.txt --gate --every 12 --max-cycles 60000

torture: tools
	@python3 tests/torture/gen.py 1 $(SEEDS) $(B)/torture
	@$(DK) make -s -j3 -f tests/torture/build.mk OUT=$(abspath $(B))/torture
	$(SUITE) $(B)/torture --max-cycles 200000

test: check riscv-tests torture
	@$(MAKE) equiv CYCLES=20000

stats: tools
	@$(NHDL) stats core/core.nhdl --top Core
	@$(NHDL) stats machine.nhdl --top Machine
