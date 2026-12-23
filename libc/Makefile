# libc: our C library. `all` needs the target toolchain (until ours works, the
# GNU cross tools inside the Docker image: tools/dk make -C libc). `check` and
# `test` only need the host compiler. `qemu-test` needs toolchain + qemu.
ROOT   := $(abspath ..)
BUILD  := $(ROOT)/build
TDIR   := $(BUILD)/target
OBJDIR := $(TDIR)/obj/libc
HDIR   := $(BUILD)/host/libc

# Cross tools (crutch): used directly when on PATH (inside the image), else
# through tools/dk. Batch a whole build in one container with
#   tools/heavy timeout 600 tools/dk make -C libc qemu-test
CROSS ?= riscv64-unknown-elf-
DK    := $(if $(shell command -v $(CROSS)gcc 2>/dev/null),,$(ROOT)/tools/dk)
ifeq ($(origin CC),default)
CC := $(DK) $(CROSS)gcc
endif
ifeq ($(origin AS),default)
AS := $(DK) $(CROSS)as
endif
ifeq ($(origin AR),default)
AR := $(DK) $(CROSS)ar
endif
NM ?= $(DK) $(CROSS)nm
HOSTCC ?= gcc

ARCHFLAGS := -march=rv32ima_zicsr_zifencei -mabi=ilp32 -mno-relax
INCLUDES  := -Iinclude -I$(ROOT)/include
# Flags only GCC understands; override with GCCFLAGS= for another compiler.
# -fno-tree-loop-distribute-patterns stops memset() and friends from being
# compiled into calls to themselves.
GCCFLAGS  ?= -pedantic -Wall -Wextra -Werror -ffreestanding -nostdlib -nostdinc \
             -fno-builtin -fno-tree-loop-distribute-patterns
CFLAGS    ?= $(ARCHFLAGS) -std=c99 -O2 $(GCCFLAGS)
ASFLAGS   ?= $(ARCHFLAGS)

CSRC := $(wildcard src/*.c)
SSRC := $(filter-out src/crt0.S,$(wildcard src/*.S))
OBJS := $(CSRC:src/%.c=$(OBJDIR)/%.o) $(SSRC:src/%.S=$(OBJDIR)/%.o)
HDRS := $(shell find include -name '*.h') $(wildcard $(ROOT)/include/n2d/*.h)
PRIV := $(wildcard src/*.h)

LIB  := $(TDIR)/lib/libc.a
CRT0 := $(TDIR)/lib/crt0.o

.PHONY: all rt math headers check host-check test qemu-progs qemu-test kernel-test clean
all: $(LIB) $(CRT0) headers rt math

# rt/ defaults to tools/dk, which does not exist inside the container: hand it
# the same tools as ours.
RT_TOOLS = CC="$(CC)" AR="$(AR)" NM="$(NM)" OBJDUMP="$(DK) $(CROSS)objdump" \
           QEMU="$(DK) qemu-riscv32"

rt:
	$(MAKE) -C rt all $(RT_TOOLS)

# libm.a; after rt, which its smoke test links
math: rt
	$(MAKE) -C math all $(RT_TOOLS)

$(OBJDIR)/%.o: src/%.c $(HDRS) $(PRIV)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

$(OBJDIR)/%.o: src/%.S $(HDRS)
	@mkdir -p $(@D)
	$(CC) $(ARCHFLAGS) $(INCLUDES) -E $< -o $(@:.o=.s)
	$(AS) $(ASFLAGS) $(@:.o=.s) -o $@

$(LIB): $(OBJS)
	@mkdir -p $(@D)
	rm -f $@
	$(AR) rcs $@ $(OBJS)

$(CRT0): $(OBJDIR)/crt0.o
	@mkdir -p $(@D)
	cp $< $@

headers: $(HDRS)
	@mkdir -p $(TDIR)/include/n2d
	cp -r include/. $(TDIR)/include/
	cp $(ROOT)/include/n2d/*.h $(TDIR)/include/n2d/

# ---- host differential tests ----
# The portable part of the library is compiled natively against our own headers,
# linked into one object, and every symbol gets an n2d_ prefix so that the tests
# can call it next to the host's libc. tests/host/shim.c provides the system
# calls.
HOSTSRC := mem str strdup ctype strtol strtod vformat sprintf vscan sscanf \
           stdio stdio_read stdio_write stdio_printf stdio_scanf stdio_file \
           tmpfile remove malloc sbrk qsort rand intmath lldiv imaxdiv mbstr \
           locale errno strerror strsignal env exit gmtime mktime strftime \
           asctime inet sigset getopt
SAN        := -fsanitize=address,undefined -fno-sanitize-recover=all
HOSTLIBFLAGS := -std=c99 -pedantic -Wall -Wextra -Werror -ffreestanding -nostdinc \
           -fno-builtin -fno-tree-loop-distribute-patterns -funsigned-char \
           -fno-pic -fno-stack-protector -U_FORTIFY_SOURCE -O1 -g $(SAN) $(INCLUDES)
HOSTFLAGS  := -std=gnu99 -Wall -Wextra -Werror -funsigned-char -fno-pie -no-pie \
           -fno-builtin -U_FORTIFY_SOURCE -Wno-format-truncation -Wno-format -Wno-format-overflow -O1 -g $(SAN)
HOSTOBJS := $(HOSTSRC:%=$(HDIR)/obj/%.o)
HOSTTESTS := string convert printf float scanf malloc stdio time misc
SCALE ?= 1

$(HDIR)/obj/%.o: src/%.c $(HDRS) $(PRIV)
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTLIBFLAGS) -c $< -o $@

$(HDIR)/n2dlibc.o: $(HOSTOBJS)
	ld -r -o $(HDIR)/all.o $(HOSTOBJS)
	nm $(HDIR)/all.o | awk '{print $$NF}' | \
	  grep -Ev '^(__asan|__ubsan|__odr_asan|_GLOBAL_|\.)' | sort -u | \
	  sed 's/.*/& n2d_&/' > $(HDIR)/rename.txt
	objcopy --redefine-syms=$(HDIR)/rename.txt $(HDIR)/all.o $@

$(HDIR)/test_%: tests/host/test_%.c tests/host/shim.c tests/host/t.h $(HDIR)/n2dlibc.o
	$(HOSTCC) $(HOSTFLAGS) $< tests/host/shim.c $(HDIR)/n2dlibc.o -o $@ -lm

host-check: $(HOSTTESTS:%=$(HDIR)/test_%)
	sh tests/headers.sh "$(HOSTCC)" $(ROOT)/include
	@for t in $(HOSTTESTS); do ASAN_OPTIONS=detect_leaks=0 TZ=UTC0 \
	  $(HDIR)/test_$$t $(SCALE) $(HDIR) || exit 1; done

check: host-check
	$(MAKE) -C rt check $(RT_TOOLS)
	$(MAKE) -C math check $(RT_TOOLS)

test: SCALE = 20
test: host-check qemu-test kernel-test
	$(MAKE) -C rt test $(RT_TOOLS)
	$(MAKE) -C math test $(RT_TOOLS)

# ---- target tests (static rv32 binaries under qemu-riscv32 user mode) ----
# Only the system calls that are bit-compatible with Linux are exercised here:
# read write openat close exit exit_group brk (SOFTWARE.md section 5). The rest
# of the POSIX layer is only compiled and linked (tests/link) until it can run
# on our kernel.
RTLIB  := $(TDIR)/lib/librt.a
TESTS  := $(basename $(notdir $(wildcard tests/qemu/*.c)))
TBUILD := $(TDIR)/libc-tests
TLINK  = $(CC) $(CFLAGS) -nostdlib -static -I$(TDIR)/include $(CRT0)

$(RTLIB): rt ;

$(TBUILD)/%: tests/qemu/%.c $(LIB) $(CRT0) $(RTLIB) headers
	@mkdir -p $(@D)
	$(TLINK) $< $(LIB) $(RTLIB) $(LIB) -o $@

# every object of the library must link with nothing but librt
$(TBUILD)/link-all: tests/link/posix.c $(LIB) $(CRT0) $(RTLIB) headers
	@mkdir -p $(@D)
	$(TLINK) $< -Wl,--whole-archive $(LIB) -Wl,--no-whole-archive $(RTLIB) -o $@

qemu-progs: $(TESTS:%=$(TBUILD)/%) $(TBUILD)/link-all

qemu-test: qemu-progs
	sh tests/no-helpers.sh "$(NM)" $(OBJDIR)
	$(DK) sh tests/run-qemu.sh $(TBUILD) $(TESTS)

# ---- the POSIX layer on our kernel, under qemu-system-riscv32 ----
# kernel/Makefile builds a private kernel whose initrd holds the test as init.
KOUT   := $(TDIR)/libc-kernel
KTREE   = bin/ dev/ etc/ tmp/ bin/init=$(TBUILD)/link-all

kernel-test: $(TBUILD)/link-all
	rm -f $(KOUT)/kernel/initrd-shell.s
	$(DK) $(MAKE) -C $(ROOT)/kernel OUT=$(KOUT) TREE="$(KTREE)" $(KOUT)/kernel.elf
	$(DK) sh tests/run-kernel.sh $(KOUT)/kernel.elf

clean:
	rm -rf $(KOUT) $(OBJDIR) $(HDIR) $(TBUILD) $(LIB) $(CRT0)
	$(MAKE) -C rt clean
	$(MAKE) -C math clean
