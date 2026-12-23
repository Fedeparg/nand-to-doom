# Math library: build/target/lib/libm.a (N2D-C, soft-float through librt).
#   all    the target library (CC= AR= select the cross toolchain)
#   check  tables up to date, host libm comparison (short), exact judge on a
#          sample, target symbols and qemu smoke test
#   test   the same with many more cases and -O0/-Os targets; rewrites ACCURACY.md
ROOT := $(abspath ../..)
SRCS := basic.c fmod.c sqrt.c exp.c log.c trig.c atan.c hyper.c floatv.c
HDRS := n2d_math.h internal.h tables.h

# Cross tools: GNU from the toolchain image (crutch until our own is ready).
ifeq ($(origin CC),default)
CC := $(ROOT)/tools/dk riscv64-unknown-elf-gcc
endif
ifeq ($(origin AR),default)
AR := $(ROOT)/tools/dk riscv64-unknown-elf-ar
endif
NM ?= $(ROOT)/tools/dk riscv64-unknown-elf-nm
QEMU ?= $(ROOT)/tools/dk qemu-riscv32
PYTHON ?= python3

STD := -std=c99 -pedantic -Wall -Wextra -Werror
ARCH ?= -march=rv32ima_zicsr_zifencei -mabi=ilp32 -mno-relax
OPT ?= -O2
TFLAGS := $(ARCH) $(STD) -ffreestanding -fno-builtin -nostdinc $(OPT)

HOSTCC ?= cc
OBJCOPY ?= objcopy
HFLAGS := $(STD) -O2 -ffp-contract=off -fno-builtin -I.

LIB := $(ROOT)/build/target/lib/libm.a
LIBRT := $(ROOT)/build/target/lib/librt.a
TOBJ := $(ROOT)/build/target/obj/math
HOBJ := $(ROOT)/build/host/test/math
OBJS := $(SRCS:%.c=$(TOBJ)/%.o)
HOBJS := $(SRCS:%.c=$(HOBJ)/%.o)

CHECK_N ?= 100000
CHECK_S ?= 300
TEST_N ?= 5000000
TEST_S ?= 5000

.PHONY: all check test check-gen check-host check-target clean
all: $(LIB)

$(TOBJ) $(HOBJ) $(dir $(LIB)):
	mkdir -p $@

# one compiler run for all files: a container start costs more than a file
$(TOBJ)/.objs: $(SRCS) $(HDRS) | $(TOBJ)
	cd $(TOBJ) && $(CC) $(TFLAGS) -c $(addprefix $(CURDIR)/,$(SRCS))
	touch $@

$(LIB): $(TOBJ)/.objs | $(dir $(LIB))
	rm -f $@
	$(AR) rcs $@ $(OBJS)

$(LIBRT):
	$(MAKE) -C ../rt all

# Same sources natively, every symbol of the library prefixed n2d_ in all
# objects, so that nothing can silently come from the host libm.
$(HOBJ)/.objs: $(SRCS) $(HDRS) | $(HOBJ)
	cd $(HOBJ) && $(HOSTCC) $(HFLAGS:-I.=-I$(CURDIR)) -ffreestanding -c $(addprefix $(CURDIR)/,$(SRCS))
	nm -g --defined-only $(HOBJS) | awk 'NF == 3 { print $$3, "n2d_" $$3 }' > $(HOBJ)/syms
	for o in $(HOBJS); do $(OBJCOPY) --redefine-syms=$(HOBJ)/syms $$o || exit 1; done
	@if nm -u $(HOBJS) | awk '$$1 == "U"' | grep -v ' n2d_'; then \
		echo "host objects need symbols from outside the library"; exit 1; fi
	touch $@

$(HOBJ)/host_test: test/host_test.c test/funcs.def $(HOBJ)/.objs
	$(HOSTCC) $(HFLAGS) $< $(HOBJS) -lm -o $@

$(HOBJ)/gen_vectors: test/gen_vectors.c test/ops.h test/funcs.def $(HOBJ)/.objs
	$(HOSTCC) $(HFLAGS) $< $(HOBJS) -o $@

$(HOBJ)/vectors.h: $(HOBJ)/gen_vectors
	$< > $@

$(TOBJ)/smoke.elf: test/start.S test/target_test.c test/ops.h test/funcs.def \
		n2d_math.h $(HOBJ)/vectors.h $(LIB) $(LIBRT)
	$(CC) $(TFLAGS) -I. -I$(HOBJ) -nostdlib -static test/start.S \
		test/target_test.c $(LIB) $(LIBRT) -o $@

check-gen: | $(HOBJ)
	$(PYTHON) -B gen/gen_tables.py > $(HOBJ)/tables.h 2> $(HOBJ)/gen.log
	cmp $(HOBJ)/tables.h tables.h

check-host: $(HOBJ)/host_test
	$(HOBJ)/host_test $(CHECK_N) $(HOBJ)/samples $(CHECK_S) > $(HOBJ)/check.md
	$(PYTHON) -B test/adjudicate.py $(HOBJ)/samples > $(HOBJ)/check-exact.md

check-target: $(TOBJ)/smoke.elf
	$(CC) $(TFLAGS) -I. -I../include -fsyntax-only test/header.c
	sh test/symbols.sh "$(NM)" $(LIB) $(LIBRT) n2d_math.h ../include/math.h
	$(QEMU) $(TOBJ)/smoke.elf

check: check-gen check-host check-target

# GCC emits different code at other levels: repeat the target checks there.
test: check-gen check-target $(HOBJ)/host_test
	$(HOBJ)/host_test $(TEST_N) $(HOBJ)/samples $(TEST_S) > $(HOBJ)/test.md
	$(PYTHON) -B test/adjudicate.py $(HOBJ)/samples > $(HOBJ)/test-exact.md
	cat test/accuracy_head.md $(HOBJ)/test-exact.md > ACCURACY.md
	echo >> ACCURACY.md
	cat $(HOBJ)/test.md >> ACCURACY.md
	for o in -O0 -Os; do \
		$(MAKE) check-target OPT=$$o TOBJ=$(TOBJ)$$o LIB=$(TOBJ)$$o/libm.a || exit 1; \
	done

clean:
	rm -rf $(TOBJ) $(TOBJ)-O0 $(TOBJ)-Os $(HOBJ) $(LIB)
