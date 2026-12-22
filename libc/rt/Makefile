# Compiler runtime: build/target/lib/librt.a (docs/contracts/SOFTWARE.md s.2).
#   all    the target library (CC= AR= select the cross toolchain)
#   check  host comparison (short), target call graph and qemu smoke test
#   test   the same with 10M+ random vectors per operation and more -O levels
ROOT := $(abspath ../..)
SRCS := int32.c int64.c bits.c fp32.c fp64.c fpconv.c
HDRS := rt_api.h rt.h fp.h

# Cross tools: GNU from the toolchain image (crutch until our own is ready).
ifeq ($(origin CC),default)
CC := $(ROOT)/tools/dk riscv64-unknown-elf-gcc
endif
ifeq ($(origin AR),default)
AR := $(ROOT)/tools/dk riscv64-unknown-elf-ar
endif
NM ?= $(ROOT)/tools/dk riscv64-unknown-elf-nm
OBJDUMP ?= $(ROOT)/tools/dk riscv64-unknown-elf-objdump
QEMU ?= $(ROOT)/tools/dk qemu-riscv32

STD := -std=c99 -pedantic -Wall -Wextra -Werror
ARCH ?= -march=rv32ima_zicsr_zifencei -mabi=ilp32 -mno-relax
OPT ?= -O2
TFLAGS := $(ARCH) $(STD) -ffreestanding -fno-builtin -nostdinc $(OPT)

HOSTCC ?= cc
OBJCOPY ?= objcopy
HFLAGS := $(STD) -O2 -ffp-contract=off -fno-builtin

LIB := $(ROOT)/build/target/lib/librt.a
TOBJ := $(ROOT)/build/target/obj/rt
HOBJ := $(ROOT)/build/host/test/rt
OBJS := $(SRCS:%.c=$(TOBJ)/%.o)
HOBJS := $(SRCS:%.c=$(HOBJ)/%.o)

CHECK_N ?= 100000
TEST_N ?= 10000000

.PHONY: all check test check-host check-target clean
all: $(LIB)

$(TOBJ) $(HOBJ) $(dir $(LIB)):
	mkdir -p $@

$(OBJS): $(TOBJ)/%.o: %.c $(HDRS) | $(TOBJ)
	$(CC) $(TFLAGS) -c $< -o $@

$(LIB): $(OBJS) | $(dir $(LIB))
	rm -f $@
	$(AR) rcs $@ $(OBJS)

# Same sources natively; every symbol they define gets the prefix rt_, so that
# they cannot clash with (or be silently replaced by) the host's libgcc.
$(HOBJS): $(HOBJ)/%.o: %.c $(HDRS) | $(HOBJ)
	$(HOSTCC) $(HFLAGS) -ffreestanding -c $< -o $@.tmp.o
	nm -g --defined-only $@.tmp.o | awk '{ print $$3, "rt_" $$3 }' > $@.syms
	$(OBJCOPY) --redefine-syms=$@.syms $@.tmp.o $@
	rm -f $@.tmp.o $@.syms

$(HOBJ)/host_test: test/host_test.c test/gen.h rt_api.h $(HOBJS)
	$(HOSTCC) $(HFLAGS) -I. $< $(HOBJS) -o $@

$(HOBJ)/gen_vectors: test/gen_vectors.c test/gen.h test/ops.h | $(HOBJ)
	$(HOSTCC) $(HFLAGS) $< -o $@

$(HOBJ)/vectors.h: $(HOBJ)/gen_vectors
	$< > $@

$(TOBJ)/smoke.elf: test/start.S test/target_test.c test/ops.h rt_api.h \
		$(HOBJ)/vectors.h $(LIB) | $(TOBJ)
	$(CC) $(TFLAGS) -I. -I$(HOBJ) -nostdlib -static test/start.S \
		test/target_test.c $(LIB) -o $@

check-host: $(HOBJ)/host_test
	$(HOBJ)/host_test $(CHECK_N) > $(HOBJ)/check.log || { cat $(HOBJ)/check.log; exit 1; }
	@tail -n 1 $(HOBJ)/check.log

check-target: $(TOBJ)/smoke.elf
	sh test/callgraph.sh "$(NM)" "$(OBJDUMP)" $(OBJS)
	$(QEMU) $(TOBJ)/smoke.elf

check: check-host check-target

# GCC emits different libcalls at other levels: repeat the target checks there.
test: $(HOBJ)/host_test check-target
	$(HOBJ)/host_test $(TEST_N)
	for o in -O0 -Os; do \
		$(MAKE) check-target OPT=$$o TOBJ=$(TOBJ)$$o LIB=$(TOBJ)$$o/librt.a || exit 1; \
	done

clean:
	rm -rf $(TOBJ) $(TOBJ)-O0 $(TOBJ)-Os $(HOBJ) $(LIB)
