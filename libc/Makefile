# libc: our C library, built by the target toolchain (TOOLCHAIN=, mk/toolchain.mk).
# host-check only needs the host compiler; user-test runs programs in user mode
# and kernel-test boots our kernel: on our emulator with TOOLCHAIN=n2d, on qemu
# with TOOLCHAIN=gnu.
ROOT   := $(abspath ..)
BUILD  := $(ROOT)/build
include ../mk/toolchain.mk
OBJDIR := $(TDIR)/obj/libc
HDIR   := $(BUILD)/host/libc

# With TOOLCHAIN=gnu, batch a whole build in one container:
#   tools/heavy timeout 600 tools/dk make -C libc TOOLCHAIN=gnu user-test
ifeq ($(origin CC),default)
CC := $(TC_CC)
endif
ifeq ($(origin AS),default)
AS := $(TC_AS)
endif
ifeq ($(origin AR),default)
AR := $(TC_AR)
endif
NM ?= $(TC_NM)

ARCHFLAGS := -march=rv32ima_zicsr_zifencei -mabi=ilp32 -mno-relax
INCLUDES  := -Iinclude -I$(ROOT)/include
# Flags only GCC understands; override with GCCFLAGS= for another compiler.
# -fno-tree-loop-distribute-patterns stops memset() and friends from being
# compiled into calls to themselves.
GCCFLAGS  ?= -pedantic -Wall -Wextra -Werror -ffreestanding -nostdlib -nostdinc \
             -fno-builtin -fno-tree-loop-distribute-patterns
CFLAGS    ?= $(ARCHFLAGS) -std=c99 $(or $(TC_OPT),-O2) $(GCCFLAGS)
ASFLAGS   ?= $(if $(filter gnu,$(TOOLCHAIN)),$(ARCHFLAGS))

CSRC := $(wildcard src/*.c)
SSRC := $(filter-out src/crt0.S,$(wildcard src/*.S))
OBJS := $(CSRC:src/%.c=$(OBJDIR)/%.o) $(SSRC:src/%.S=$(OBJDIR)/%.o)
HDRS := $(shell find include -name '*.h') $(wildcard $(ROOT)/include/n2d/*.h)
PRIV := $(wildcard src/*.h)

LIB  := $(TDIR)/lib/libc.a
CRT0 := $(TDIR)/lib/crt0.o

.PHONY: all rt math headers check host-check test user-progs user-test qemu-test kernel-test clean
all: $(LIB) $(CRT0) headers rt math

rt:
	$(MAKE) -C rt all

# libm.a; after rt, which its smoke test links
math: rt
	$(MAKE) -C math all

$(OBJDIR)/%.o: src/%.c $(HDRS) $(PRIV) $(TC_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

$(OBJDIR)/%.o: src/%.S $(HDRS) $(TC_DEPS)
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
	$(MAKE) -C rt check
	$(MAKE) -C math check

test: SCALE = 20
test: host-check user-test kernel-test
	$(MAKE) -C rt test
	$(MAKE) -C math test

# ---- target tests: static binaries in user mode, on our emulator (n2d) or qemu-riscv32 (gnu) ----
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
	$(TLINK) $< $(filter-out $(OBJDIR)/crt0.o,$(OBJS)) $(RTLIB) -o $@

user-progs: $(TESTS:%=$(TBUILD)/%) $(TBUILD)/link-all

user-test: user-progs
	sh tests/no-helpers.sh "$(NM)" $(OBJDIR)
ifeq ($(TOOLCHAIN),n2d)
	sh tests/run-user.sh "$(EMU) --env N2D_TEST=hello --user" $(TBUILD) $(TESTS)
else
	$(DK) sh tests/run-user.sh "qemu-riscv32 -E N2D_TEST=hello" $(TBUILD) $(TESTS)
endif

# QEMU as the judge of the programs of either toolchain
qemu-test: user-progs
	$(or $(DK:$(ROOT)/mk/no-container=$(ROOT)/tools/dk),sh -c 'exec "$$@"' -) \
	  sh tests/run-user.sh "qemu-riscv32 -E N2D_TEST=hello" $(TBUILD) $(TESTS)

# ---- the POSIX layer on our kernel ----
# kernel/Makefile builds a private kernel whose initrd holds the test as init.
KOUT   := $(TDIR)/libc-kernel
KTREE   = bin/ dev/ etc/ tmp/ bin/init=$(TBUILD)/link-all

kernel-test: $(TBUILD)/link-all
	rm -f $(KOUT)/kernel/initrd-shell.s
	$(TC_CONTAINER) $(MAKE) -C $(ROOT)/kernel TOOLCHAIN=$(TOOLCHAIN) OUT=$(KOUT) TREE="$(KTREE)" $(KOUT)/kernel.elf
	$(TC_CONTAINER) sh tests/run-kernel.sh "$(TC_MACHINE)" $(KOUT)/kernel.elf

clean:
	rm -rf $(KOUT) $(OBJDIR) $(HDIR) $(TBUILD) $(LIB) $(CRT0)
	$(MAKE) -C rt clean
	$(MAKE) -C math clean
