# Userland: init, sh, the utilities and make.
#
#   all     cross-build everything against our libc and install it into the
#           staging tree $(ROOTFS) = build/target/root (image builders pick it up)
#   host    the same sources natively, with sanitizers (build/host/user/bin)
#   check   host tests (tests/user/host.py): pure code, and differential tests
#           against dash and coreutils
#   test    check, plus the in-system suite on our kernel under n2d-emu (needs
#           the emulator: cargo build --release -p n2d-emu); the machine boots
#           from a disk image whose n2fs file system is the staging tree
#   kernel  a kernel whose initrd is the staging tree:
#           build/target/user-kernel/kernel.elf
#           Variables: ROOTFS (tree to pack), KOUT (where the kernel is built),
#           EXTRA_TREE (more mkinitrd entries, e.g. etc/autorun=FILE)
#
# The kernel build takes the initrd contents from its variable TREE (see
# kernel/Makefile); `make -C user kernel` computes it from $(ROOTFS). Only files
# under bin/ are executable in an initrd (kernel/tools/mkinitrd.c).
#
# install copies over the staging tree without emptying it first; `clean` does.
# Without the cross toolchain on PATH the target build runs itself in the
# container (tools/dk). Wrap long runs: tools/heavy timeout 600 make -C user all
# Toolchain: CC= AS= LD= AR=. CC, AS and AR are GNU by default (a bootstrap
# crutch); LD is our nld, built from cc/ld. LD=riscv64-unknown-elf-ld for GNU ld.
ROOT   := $(abspath ..)
CROSS  ?= riscv64-unknown-elf-
TDIR   := $(ROOT)/build/target
ROOTFS ?= $(TDIR)/root
OBJ    := $(TDIR)/obj/user
HDIR   := $(ROOT)/build/host/user
KOUT   ?= $(TDIR)/user-kernel
EMU    ?= $(ROOT)/target/release/n2d-emu
.DEFAULT_GOAL := all

LIBSRC  := util regex glob lcs echo printf test fsutil mode
PROGS   := true false echo printf test pwd env sleep yes cat ls cp mv rm mkdir rmdir \
           touch ln head tail wc sort uniq cut tr tee grep sed find xargs basename \
           dirname date uname kill du stat od hexdump cmp diff more clear reset \
           which seq dd sync mount-info poweroff chmod df
# our own system calls: not built for the host
TARGET_ONLY := ps
# installed under a second name too: new-name:program
COPIES  := [:test reboot:poweroff less:more
SHSRC   := parse expand exec vars builtins edit main
ALLPROG := $(PROGS) $(TARGET_ONLY) sh make init

.PHONY: all host check test kernel kerneldisk clean install

# ---- host build (tests) ----
HOSTCC ?= gcc
SAN    ?= -fsanitize=address,undefined -fno-sanitize-recover=all
HCFLAGS := -std=c99 -pedantic -Wall -Wextra -Werror -funsigned-char -g -O1 $(SAN) \
           -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -Ilib -Ish
HLIB   := $(LIBSRC:%=$(HDIR)/obj/lib/%.o)
HDRS   := $(wildcard lib/*.h sh/*.h)
HBIN   := $(HDIR)/bin

host: $(PROGS:%=$(HBIN)/%) $(HBIN)/sh $(HBIN)/make
	@for p in $(COPIES); do cp $(HBIN)/$${p#*:} "$(HBIN)/$${p%%:*}"; done

$(HDIR)/obj/%.o: %.c $(HDRS)
	@mkdir -p $(@D)
	$(HOSTCC) $(HCFLAGS) -c $< -o $@
$(HBIN)/sh: $(SHSRC:%=$(HDIR)/obj/sh/%.o) $(HLIB)
	@mkdir -p $(@D)
	$(HOSTCC) $(SAN) $^ -o $@
$(HBIN)/make: $(HDIR)/obj/make/make.o $(HLIB)
	@mkdir -p $(@D)
	$(HOSTCC) $(SAN) $^ -o $@
$(HBIN)/%: $(HDIR)/obj/bin/%.o $(HLIB)
	@mkdir -p $(@D)
	$(HOSTCC) $(SAN) $^ -o $@

check: host
	python3 $(ROOT)/tests/user/host.py $(HBIN)

# ---- target build ----
ifeq ($(shell command -v $(CROSS)gcc),)

all install:
	$(ROOT)/tools/dk make -j3 -C $(CURDIR) $(MAKEOVERRIDES) $@
kernel:
	$(ROOT)/tools/dk make -j3 -C $(CURDIR) $(filter-out EMU=%,$(MAKEOVERRIDES)) kernel
kerneldisk:
	$(ROOT)/tools/dk make -j3 -C $(ROOT)/kernel all
else

ifeq ($(origin CC),default)
CC := $(CROSS)gcc
endif
ifeq ($(origin AS),default)
AS := $(CROSS)as
endif
ifeq ($(origin AR),default)
AR := $(CROSS)ar
endif
NLD := $(OBJ)/tools/nld
ifeq ($(origin LD),default)
LD := $(NLD)
endif

ARCHFLAGS ?= -march=rv32ima_zicsr_zifencei -mabi=ilp32 -mno-relax -msmall-data-limit=0
GCCFLAGS  ?= -pedantic -Wall -Wextra -Werror -ffreestanding -nostdlib -nostdinc -fno-builtin
CFLAGS    ?= $(ARCHFLAGS) -std=c99 -Os $(GCCFLAGS)
INCLUDES  := -I$(TDIR)/include -Ilib -Ish
# GNU ld only: our own linker needs none of these.
ifneq ($(findstring $(CROSS),$(LD)),)
LDFLAGS ?= -m elf32lriscv -z separate-code -s
endif
CRT0 := $(TDIR)/lib/crt0.o
LIBS := $(TDIR)/lib/libc.a $(TDIR)/lib/librt.a $(TDIR)/lib/libc.a
# our linker is a build prerequisite of the programs when it is the one in use
LDDEP := $(filter $(NLD),$(LD))
# an archive, so that each program only takes what it uses
TLIB := $(OBJ)/libuser.a
BIN  := $(OBJ)/bin.out

all: install

$(TDIR)/.libc-built: $(shell find $(ROOT)/libc -name '*.[chS]')
	$(MAKE) -C $(ROOT)/libc all CC="$(CC)" AS="$(AS)" AR="$(AR)"
	touch $@

$(OBJ)/%.o: %.c $(HDRS) $(TDIR)/.libc-built
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

$(NLD): $(wildcard $(ROOT)/cc/ld/*.[ch]) $(wildcard $(ROOT)/cc/as/*.h $(ROOT)/cc/ar/*.h)
	$(MAKE) -C $(ROOT)/cc/ld OUT=$(OBJ)/tools CC=$(HOSTCC) CFLAGS=-O2 all

$(TLIB): $(LIBSRC:%=$(OBJ)/lib/%.o)
	$(AR) rcs $@ $^

link = @mkdir -p $(@D); echo "LD $@"; \
       $(LD) $(LDFLAGS) -Ttext=0x10000 -e _start -o $@ $(CRT0) $(filter %.o,$^) $(TLIB) $(LIBS)

$(BIN)/sh: $(SHSRC:%=$(OBJ)/sh/%.o) $(TLIB) $(LDDEP)
	$(link)
$(BIN)/make: $(OBJ)/make/make.o $(TLIB) $(LDDEP)
	$(link)
$(BIN)/init: $(OBJ)/init/init.o $(TLIB) $(LDDEP)
	$(link)
$(BIN)/%: $(OBJ)/bin/%.o $(TLIB) $(LDDEP)
	$(link)
# keep the objects that only a pattern rule names; a bare .SECONDARY would also
# stop a missing $(TLIB) from being built
.SECONDARY: $(PROGS:%=$(OBJ)/bin/%.o) $(TARGET_ONLY:%=$(OBJ)/bin/%.o)

install: $(ALLPROG:%=$(BIN)/%)
	mkdir -p $(ROOTFS)/bin $(ROOTFS)/etc $(ROOTFS)/home $(ROOTFS)/tmp \
	         $(ROOTFS)/usr/include $(ROOTFS)/usr/lib $(ROOTFS)/usr/src
	cp $(ALLPROG:%=$(BIN)/%) $(ROOTFS)/bin/
	for p in $(COPIES); do cp $(ROOTFS)/bin/$${p#*:} "$(ROOTFS)/bin/$${p%%:*}"; done
	cp etc/rc etc/motd etc/profile $(ROOTFS)/etc/
	cp -r home/. $(ROOTFS)/home/
	chmod 755 $(ROOTFS)/home/*.sh
	cp -r $(TDIR)/include/. $(ROOTFS)/usr/include/
	cp $(TDIR)/lib/crt0.o $(TDIR)/lib/libc.a $(TDIR)/lib/librt.a $(ROOTFS)/usr/lib/

# -W forces the initrd to be packed again: its contents are not a dependency
kernel: install
	tree=$$(cd $(ROOTFS) && find . -mindepth 1 | sed 's|^\./||' | LC_ALL=C sort | \
	  while read -r p; do if [ -d "$$p" ]; then echo "$$p/"; else echo "$$p=$(ROOTFS)/$$p"; fi; done); \
	$(MAKE) -C $(ROOT)/kernel -W initrd/motd OUT=$(KOUT) TREE="$$(echo $$tree) $(EXTRA_TREE)" $(KOUT)/kernel.elf

kerneldisk:
	$(MAKE) -C $(ROOT)/kernel all

endif

# the host suite, the staging tree, the kernel that boots from disk with its ROM,
# the image tools, then the in-system suite; one after the other
test:
	$(MAKE) check
	$(MAKE) install
	$(MAKE) kerneldisk
	$(MAKE) -C $(ROOT)/fs all
	N2D_EMU=$(EMU) python3 $(ROOT)/tests/user/target.py $(TDIR) $(ROOTFS)

# fixed paths under build/, whatever ROOTFS or KOUT say
clean:
	rm -rf $(ROOT)/build/target/obj/user $(ROOT)/build/host/user $(ROOT)/build/target/root \
	       $(ROOT)/build/target/user-kernel
	rm -f $(ROOT)/build/target/.libc-built
