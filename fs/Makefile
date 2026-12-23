# n2fs: library, tools and tests (host build). `check` < 2 min; `test` is long:
#   tools/heavy timeout 1500 make -C fs test        (or its parts: test-diff, test-crash, ...)
# The kernel compiles $(LIB_SRC) itself, with its own flags. `target` builds the tools for
# our system in $(TDIR)/fs (TOOLCHAIN=, mk/toolchain.mk); `target-test` runs them in user mode.
include ../mk/toolchain.mk
.DEFAULT_GOAL := all
CC      := gcc
BUILD   := ../build/fs
BIN     := $(BUILD)/bin
STRICT  := -std=c99 -pedantic -Wall -Wextra -Werror
CFLAGS  := $(STRICT) -O2 -g -I../include
SAN     := $(STRICT) -O1 -g -I../include -funsigned-char -fsanitize=address,undefined -fno-sanitize-recover=all
SECS    ?= 200
SEED    ?= 1000

LIB_SRC := cache.c inode.c dir.c ops.c super.c check.c
HDR     := $(wildcard *.h tests/*.h tools/*.h) ../include/n2d/abi.h
LIB     := $(BUILD)/libn2fs.a
WORLD   := tests/testlib.c tests/model.c tests/driver.c tests/host.c tests/icheck.c
TOOLS   := $(BIN)/mkfs.n2fs $(BIN)/fsck.n2fs $(BIN)/n2fs-tool
TESTS   := diff crash fuzz unit

.PHONY: all check test test-diff test-crash test-fuzz test-unit test-mutants target target-test clean
all: $(LIB) $(TOOLS)

$(BUILD)/obj/%.o: %.c $(HDR)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c -o $@ $<

$(LIB): $(LIB_SRC:%.c=$(BUILD)/obj/%.o)
	rm -f $@
	ar rcs $@ $^

$(BIN)/mkfs.n2fs: $(addprefix $(BUILD)/obj/tools/,mkfs.o common.o copy.o hostdir.o) $(LIB)
$(BIN)/fsck.n2fs: $(addprefix $(BUILD)/obj/tools/,fsck.o common.o) $(LIB)
$(BIN)/n2fs-tool: $(addprefix $(BUILD)/obj/tools/,n2fs-tool.o common.o copy.o hostdir.o) $(LIB)
$(TOOLS):
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -o $@ $^

$(TESTS:%=$(BUILD)/test_%): $(BUILD)/test_%: tests/test_%.c $(WORLD) $(LIB_SRC) $(HDR)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -o $@ $< $(WORLD) $(LIB_SRC)
$(TESTS:%=$(BUILD)/san_%): $(BUILD)/san_%: tests/test_%.c $(WORLD) $(LIB_SRC) $(HDR)
	@mkdir -p $(@D)
	$(CC) $(SAN) -o $@ $< $(WORLD) $(LIB_SRC)

check: all $(TESTS:%=$(BUILD)/san_%) $(BUILD)/test_diff $(BUILD)/test_crash
	tests/test_tools.sh $(BIN)
	$(BUILD)/san_unit
	$(BUILD)/san_diff -r 2 -n 3000
	$(BUILD)/test_diff -r 1 -n 20000 -s 100
	rm -rf $(BUILD)/host && mkdir -p $(BUILD)/host
	$(BUILD)/test_diff -r 1 -n 4000 -p mixed -H $(BUILD)/host
	$(BUILD)/san_crash -n 40 -s 5
	$(BUILD)/test_crash
	$(BUILD)/san_fuzz -n 6000

# Long runs. SECS = seconds for each randomised part, SEED = first seed.
test: check test-unit test-diff test-crash test-fuzz test-mutants target-test

test-unit: $(BUILD)/test_unit
	$(BUILD)/test_unit long
test-diff: $(BUILD)/test_diff $(BUILD)/san_diff
	$(BUILD)/test_diff -t $(SECS) -n 30000 -s $(SEED)
	$(BUILD)/san_diff -t 60 -n 8000 -s $(SEED)
	for s in 1 2 3 4 5 6 7 8; do for p in mixed names sparse; do rm -rf $(BUILD)/host; mkdir -p $(BUILD)/host; \
	  $(BUILD)/test_diff -r 1 -n 10000 -p $$p -s $$((s + $(SEED))) -H $(BUILD)/host || exit 1; done; done
	rm -rf $(BUILD)/host
test-crash: $(BUILD)/test_crash
	$(BUILD)/test_crash -t $(SECS) -n 250 -v 3 -s $(SEED)
test-fuzz: $(BUILD)/san_fuzz
	$(BUILD)/san_fuzz -t $(SECS) -s $(SEED)
test-mutants:
	tests/mutants.sh $(BUILD)

# ---- the 32-bit target ----
TARGET  := $(TDIR)/fs
TLIBC   := $(TDIR)/lib/crt0.o $(TDIR)/lib/libc.a $(TDIR)/lib/librt.a
TFLAGS  := -march=rv32ima_zicsr_zifencei -mabi=ilp32 -mno-relax $(STRICT) $(or $(TC_OPT),-O2) -ffreestanding -nostdlib
TTOOL    = $(TC_CC) $(TFLAGS) -nostdinc -static -DNO_SYMLINKS -I../include -isystem $(TDIR)/include -o $@ $(filter %.c,$^) \
	   $(TLIBC) $(TDIR)/lib/libc.a

.PHONY: libc
libc:
	$(MAKE) -C ../libc all
$(TARGET)/mkfs.n2fs: $(addprefix tools/,mkfs.c common.c copy.c hostdir.c)
$(TARGET)/fsck.n2fs: $(addprefix tools/,fsck.c common.c)
$(TARGET)/n2fs-tool: $(addprefix tools/,n2fs-tool.c common.c copy.c hostdir.c)
$(TARGET)/%: $(LIB_SRC) $(HDR) $(TC_DEPS) | libc
	@mkdir -p $(@D)
	$(TTOOL)
target: $(TARGET)/mkfs.n2fs $(TARGET)/fsck.n2fs $(TARGET)/n2fs-tool

# The same workload on the target and on the host must print the same; and each side
# checks and reads the file system that the other one's tools made. The tools run on our
# emulator whoever built them: our lseek is not the one of Linux, which QEMU's user mode has.
target-test: all target
	$(CC) $(CFLAGS) -DHOST -o $(BUILD)/smoke_host tests/smoke32.c $(LIB_SRC)
	$(TC_CC) $(TFLAGS) -I../include $(if $(filter gnu,$(TOOLCHAIN)),,-nostdinc -isystem ../libc/include) \
	  -o $(TARGET)/smoke tests/smoke32_start.S tests/smoke32.c $(LIB_SRC) $(TDIR)/lib/librt.a
	$(BUILD)/smoke_host > $(TARGET)/smoke_host.txt
	$(TC_USER) $(TARGET)/smoke | tee $(TARGET)/smoke.txt
	cmp $(TARGET)/smoke_host.txt $(TARGET)/smoke.txt
	tests/target_tools.sh $(BIN) $(TARGET) "$(EMU) --user"

clean:
	rm -rf $(BUILD) $(TARGET)
