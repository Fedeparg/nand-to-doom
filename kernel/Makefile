# Kernel build and tests.
#   all    kernel.elf (interactive shell), the two test kernels, kernel-crash.elf (the only
#          one that /dev/kstat can ask to panic, for the tests of those paths), rom.bin
#   check  socket.c on the host; boot, quick in-system suite, terminal, shell; then the same suite
#          plus devices, ROM and disk on our emulator (EMU=, which has to be built)
#   test   check, plus the full suite, the panic paths, and all of it at other -O levels
#   qemu-check  check's first part on QEMU, whatever the toolchain
# TOOLCHAIN=gnu runs the first part of the tests on QEMU, TOOLCHAIN=n2d on our emulator.
# On a host without the cross toolchain, TOOLCHAIN=gnu runs itself in the container
# (tools/dk); long runs are the caller's to wrap in tools/heavy.
# Finer than TOOLCHAIN= (mk/toolchain.mk): CC= AS= (a driver) LD= NM=.
TOP := ..
include ../mk/toolchain.mk
.DEFAULT_GOAL := all
.PHONY: all check test clean mini rom check-n2d qemu-check

# The emulator is a host binary, so this part runs outside the container.
check-n2d:
ifeq ($(wildcard $(EMU)),)
	@echo "kernel tests: no emulator at $(EMU): cargo build --release -p n2d-emu" >&2; exit 1
else
	$(if $(wildcard $(TOP)/fs/Makefile),$(MAKE) -C $(TOP)/fs all)
	N2D_EMU=$(EMU) python3 $(TOP)/tests/kernel/run.py --n2d $(TDIR)
	N2D_EMU=$(EMU) python3 $(TOP)/tests/kernel/net.py --gateway --host $(TDIR)
endif

ifneq ($(TC_CONTAINER),)

all clean qemu-check:
	$(TOP)/tools/dk make -j3 -C $(CURDIR) $(filter-out EMU=%,$(MAKEOVERRIDES)) TOOLCHAIN=gnu $@
check test:
	$(TOP)/tools/dk make -j3 -C $(CURDIR) $(filter-out EMU=%,$(MAKEOVERRIDES)) TOOLCHAIN=gnu $@
	@$(MAKE) --no-print-directory check-n2d

else
CC := $(if $(filter default,$(origin CC)),$(TC_CC),$(CC))
AS := $(if $(filter default,$(origin AS)),$(CC),$(AS))
LD := $(if $(filter default,$(origin LD)),$(TC_LD),$(LD))
NM ?= $(TC_NM)
OPT ?= $(or $(TC_OPT),-O2)
OUT ?= $(TDIR)
KOUT := $(OUT)/kernel
HOUT ?= $(TC_HBIN)
ARCHFLAGS ?= -march=rv32ima_zicsr_zifencei -mabi=ilp32 -mno-relax -msmall-data-limit=0 -fno-reorder-functions
CFLAGS := $(ARCHFLAGS) -std=c99 -pedantic -Wall -Wextra -Werror -ffreestanding -nostdlib -nostdinc -fno-builtin $(OPT) -I$(TOP)/include
# GNU ld: -n keeps the ELF headers out of the first segment, which would start
# below RAM; three of the boundary symbols of SOFTWARE.md section 3 are missing.
# These are for GNU ld only; our own linker needs none of them.
ifneq ($(findstring $(CROSS),$(LD)),)
LDFLAGS ?= -m elf32lriscv -n --no-warn-rwx-segments '--defsym=__text_start=ADDR(.text)' \
	'--defsym=__rodata_start=ADDR(.rodata)' '--defsym=__data_start=ADDR(.data)'
endif
# static: the container and the host run each other's
HOSTCFLAGS := -std=c99 -pedantic -Wall -Wextra -Werror -O2 -static -I$(TOP)/include

# entry.S must stay first: execution starts at the first byte of .text.
SRCS := entry.S trap.S switch.S csr.S uaccess.S string.S varargs.S tramp.S \
	util.c fmt.c page.c time.c irq.c vm.c trap.c tty.c console.c pty.c random.c \
	proc.c signal.c exec.c syscall.c file.c vfs.c ramfs.c devfs.c initrd.c \
	shm.c memdev.c crash_none.c n2ddev.c netdev.c local.c socket.c main.c
# _s: trap.S and trap.c would collide
OBJS := $(patsubst %.S,$(KOUT)/%_s.o,$(filter %.S,$(SRCS))) $(patsubst %.c,$(KOUT)/%.o,$(filter %.c,$(SRCS)))
HDRS := $(wildcard *.h) $(TOP)/include/n2d/abi.h $(TOP)/include/n2d/defs.h

# The disk file system library joins the build as soon as fs/ is in the tree.
# It uses 64-bit arithmetic, hence the runtime library's integer helpers.
FSDIR ?= $(TOP)/fs
ifneq ($(wildcard $(FSDIR)/n2fs.h),)
FSSRC := cache.c inode.c dir.c ops.c super.c check.c
OBJS += $(KOUT)/n2fs_glue.o $(patsubst %.c,$(KOUT)/fs_%.o,$(FSSRC)) $(KOUT)/rt_int64.o $(KOUT)/rt_bits.o
FSINC := -I$(FSDIR) -I$(if $(wildcard $(TOP)/libc/include/stdint.h),$(TOP)/libc/include,compat)
else
OBJS += $(KOUT)/n2fs_none.o
endif

# The TCP/IP stack
NETDIR := $(TOP)/net
OBJS += $(KOUT)/n2net_glue.o $(patsubst %.c,$(KOUT)/net_%.o,core.c arp.c ip.c udp.c tcp.c sock.c dhcp.c dns.c)
NETINC := -I$(if $(wildcard $(TOP)/libc/include/stdint.h),$(TOP)/libc/include,compat)

MINI := $(OUT)/mini
PROGS := init sh echo cat ls hello ktest ttytest intest nettest fuzz
TREE := bin/ dev/ etc/ home/ tmp/ $(foreach p,$(PROGS),bin/$(p)=$(MINI)/$(p)) \
	etc/motd=initrd/motd etc/hello.sh=initrd/hello.sh bin/script=initrd/script.sh

all: $(OUT)/kernel.elf $(OUT)/kernel-quick.elf $(OUT)/kernel-full.elf $(OUT)/kernel-crash.elf $(HOUT)/mkdisk rom

rom:
	$(MAKE) -C $(TOP)/rom OUT=$(OUT) HOUT=$(HOUT)

mini:
	$(MAKE) -C $(TOP)/user/mini OUT=$(if $(filter /%,$(OUT)),$(MINI),$(TOP)/$(MINI)) OPT='$(OPT)'

$(KOUT) $(HOUT):
	mkdir -p $@
$(KOUT)/%_s.o: %.S layout.h $(TC_DEPS) | $(KOUT)
	$(AS) $(ARCHFLAGS) -I$(TOP)/include -c $< -o $@
$(KOUT)/%.o: %.c $(HDRS) $(TC_DEPS) | $(KOUT)
	$(CC) $(CFLAGS) -c $< -o $@
$(KOUT)/crash.o: crash/crash.c $(HDRS) $(TC_DEPS) | $(KOUT)
	$(CC) $(CFLAGS) -c $< -o $@
$(KOUT)/n2fs_glue.o: n2fs_glue.c $(HDRS) $(wildcard $(FSDIR)/*.h) $(TC_DEPS) | $(KOUT)
	$(CC) $(CFLAGS) $(FSINC) -c $< -o $@
$(KOUT)/fs_%.o: $(FSDIR)/%.c $(wildcard $(FSDIR)/*.h) $(TC_DEPS) | $(KOUT)
	$(CC) $(CFLAGS) $(FSINC) -c $< -o $@
$(KOUT)/n2net_glue.o: n2net_glue.c $(HDRS) $(wildcard $(NETDIR)/*.h) $(TC_DEPS) | $(KOUT)
	$(CC) $(CFLAGS) $(NETINC) -c $< -o $@
$(KOUT)/net_%.o: $(NETDIR)/%.c $(wildcard $(NETDIR)/*.h) $(TC_DEPS) | $(KOUT)
	$(CC) $(CFLAGS) $(NETINC) -c $< -o $@
$(KOUT)/rt_%.o: $(TOP)/libc/rt/%.c $(TC_DEPS) | $(KOUT)
	$(CC) $(CFLAGS) -c $< -o $@
$(HOUT)/%: tools/%.c | $(HOUT)
	$(HOSTCC) $(HOSTCFLAGS) $< -o $@

# socket.c on the host, over a made-up stack. The sanitizers cannot be linked statically, so it stays
# with the objects of one toolchain: the container and the host do not run each other's.
$(KOUT)/sockrecv: $(TOP)/tests/kernel/sockrecv.c socket.c $(HDRS) | $(KOUT)
	$(HOSTCC) $(filter-out -static,$(HOSTCFLAGS)) -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
		-ffreestanding -Wno-int-to-pointer-cast $< -o $@

$(KOUT)/initrd-shell.s: $(HOUT)/mkinitrd mini $(wildcard initrd/*)
	$(HOUT)/mkinitrd -s -o $@ $(TREE)
$(KOUT)/initrd-%.s: $(HOUT)/mkinitrd mini $(wildcard initrd/*)
	$(HOUT)/mkinitrd -s -o $@ $(TREE) etc/autorun=initrd/autorun-$*
$(KOUT)/initrd-%.o: $(KOUT)/initrd-%.s $(TC_DEPS)
	$(AS) $(ARCHFLAGS) -c $< -o $@

define link
	$(LD) $(LDFLAGS) -Ttext=0x80000000 -e _start -o $@ $(filter %.o,$^)
	@$(NM) $@ | grep -q '^80000000 T _start$$' || { echo "$@: _start is not first"; rm -f $@; exit 1; }
endef
$(OUT)/kernel.elf: $(OBJS) $(KOUT)/initrd-shell.o $(TC_DEPS)
	$(link)
$(OUT)/kernel-%.elf: $(OBJS) $(KOUT)/initrd-%.o $(TC_DEPS)
	$(link)
# The shell again, in a kernel that crashes when /dev/kstat is told to.
$(OUT)/kernel-crash.elf: $(filter-out $(KOUT)/crash_none.o,$(OBJS)) $(KOUT)/crash.o $(KOUT)/initrd-shell.o $(TC_DEPS)
	$(link)
.SECONDARY:

RUN := python3 $(TOP)/tests/kernel/run.py
RUNNET := python3 $(TOP)/tests/kernel/net.py
LEVELS := -O0
ifeq ($(TOOLCHAIN),n2d)
LEVELS := $(TC_LEVELS)
# the same tests, booted on our emulator instead of QEMU
check test: export N2D_MACHINE := $(TC_MACHINE) {kernel}
check: check-n2d
check-n2d: check-boot
qemu-check: all
	$(TOP)/tools/dk $(RUN) --boot --quick --tty --shell --fuzz $(OUT)
	$(TOP)/tools/dk $(RUNNET) --local $(OUT)
else
qemu-check: check-boot
endif
.PHONY: check-boot check-sockrecv
check-sockrecv: $(KOUT)/sockrecv
	$(KOUT)/sockrecv
check-boot: all
	$(RUN) --boot --quick --tty --shell --fuzz $(OUT)
	$(RUNNET) --local $(OUT)
check: check-sockrecv check-boot
test: check
	$(RUN) --full --panic --fuzz-long $(OUT)
	for o in $(LEVELS); do \
		$(MAKE) OPT=$$o OUT=$(OUT)/o$${o#-O} $(OUT)/o$${o#-O}/kernel.elf $(OUT)/o$${o#-O}/kernel-full.elf && \
		$(RUN) --boot --full --tty --shell $(OUT)/o$${o#-O} || exit 1; \
	done
clean:
	rm -rf $(KOUT) $(MINI) $(OUT)/kernel*.elf $(OUT)/o[012]

endif
