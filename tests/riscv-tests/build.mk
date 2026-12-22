# Builds the official riscv-tests for our ISA. Runs inside the toolchain container (see `run`):
#   make -f build.mk SRC=<riscv-tests checkout> OUT=<dir>
# The test lists come from upstream's Makefrags; only -march differs (no F/D/C on this machine).
SUITES := rv32ui rv32um rv32ua rv32mi rv32si
CC     := riscv64-unknown-elf-gcc
CFLAGS := -march=rv32ima_zicsr_zifencei -mabi=ilp32 -static -mcmodel=medany -fvisibility=hidden \
          -nostdlib -nostartfiles -Wl,--no-warn-rwx-segments -I$(SRC)/isa/macros/scalar
VENV   := $(SRC)/env/v
HERE   := $(dir $(lastword $(MAKEFILE_LIST)))

include $(foreach s,$(SUITES),$(SRC)/isa/$(s)/Makefrag)

P := $(foreach s,$(SUITES),$($(s)_p_tests))
V := $(foreach s,$(SUITES),$($(s)_v_tests))

.PHONY: all
all: $(addprefix $(OUT)/,$(P) $(V))
	@printf '%s\n' $(P) $(V) > $(OUT)/list

# rv32ui-p-add -> rv32ui/add.S
source = $(SRC)/isa/$(word 1,$(subst -$(1)-, ,$(2)))/$(word 2,$(subst -$(1)-, ,$(2))).S

$(addprefix $(OUT)/,$(P)): $(OUT)/%:
	@$(CC) $(CFLAGS) -I$(SRC)/env/p -T$(SRC)/env/p/link.ld $(call source,p,$*) -o $@

# ENTROPY seeds the page-allocation order of env/v; fixed so that runs repeat.
$(addprefix $(OUT)/,$(V)): $(OUT)/%:
	@$(CC) $(CFLAGS) -DENTROPY=0x1234567 -std=gnu99 -O2 -I$(VENV) -I$(HERE)include -T$(VENV)/link.ld \
	  $(VENV)/entry.S $(VENV)/vm.c $(VENV)/string.c $(call source,v,$*) -o $@
