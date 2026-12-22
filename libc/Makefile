# libc: our C library. `all` needs the target toolchain (until ours works, the
# GNU cross tools inside the Docker image: tools/dk make -C libc). `check` and
# `test` only need the host compiler. `qemu-test` needs toolchain + qemu.
ROOT   := ..
BUILD  := $(ROOT)/build
TDIR   := $(BUILD)/target
OBJDIR := $(TDIR)/obj/libc
HDIR   := $(BUILD)/host/libc

CROSS ?= riscv64-unknown-elf-
ifeq ($(origin CC),default)
CC := $(CROSS)gcc
endif
ifeq ($(origin AS),default)
AS := $(CROSS)as
endif
ifeq ($(origin AR),default)
AR := $(CROSS)ar
endif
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

.PHONY: all headers check test qemu-progs qemu-test clean
all: $(LIB) $(CRT0) headers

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

check: $(HOSTTESTS:%=$(HDIR)/test_%)
	@for t in $(HOSTTESTS); do ASAN_OPTIONS=detect_leaks=0 TZ=UTC0 \
	  $(HDIR)/test_$$t $(SCALE) $(HDIR) || exit 1; done

test: SCALE = 20
test: check

# ---- target tests (static rv32 binaries under qemu-riscv32 user mode) ----
# rt/ is used when present; until then GCC's libgcc is a temporary crutch.
RTLIB  ?= $(if $(wildcard $(TDIR)/lib/librt.a),$(TDIR)/lib/librt.a,-lgcc)
TESTS  := $(basename $(notdir $(wildcard tests/target/*.c)))
TBUILD := $(TDIR)/libc-tests

$(TBUILD)/%: tests/target/%.c $(LIB) $(CRT0) headers
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -nostdlib -static -I$(TDIR)/include $(CRT0) $< $(LIB) $(RTLIB) -o $@

qemu-progs: $(TESTS:%=$(TBUILD)/%)

qemu-test: qemu-progs
	sh tests/run-qemu.sh $(TBUILD) $(TESTS)

clean:
	rm -rf $(OBJDIR) $(HDIR) $(TBUILD) $(LIB) $(CRT0)
