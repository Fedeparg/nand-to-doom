# The target toolchain, for every Makefile that builds code for the N2D machine.
#
#   make TOOLCHAIN=n2d    (default) ours: ncc, nas, nld, nar, nnm (cc/, built with the host compiler on demand).
#                         Output in build/target-n2d. Never starts a container.
#   make TOOLCHAIN=gnu    the reference: riscv64-unknown-elf-gcc and binutils, from the PATH or else
#                         through tools/dk. Output in build/target.
#
# Include it before the first rule. It leaves the default goal alone and defines
#
#   TDIR          the output tree: lib/ include/ obj/ kernel.elf rom.bin root/ ...
#   TC_HBIN       host programs (build/host/bin), the same for both toolchains
#   TC_CC         C compiler driver; also assembles and preprocesses .S files
#   TC_AS TC_LD TC_AR TC_NM    assembler (.s only), linker, archiver, symbol lister
#   TC_OBJDUMP    disassembler that knows -dr
#   TC_OPT        optimisation level that replaces a directory's own choice (n2d: N2D_OPT); may be empty
#   TC_LEVELS     the other levels at which `test` repeats the target checks
#   TC_USER       runs a user mode program: $(TC_USER) prog args
#   TC_MACHINE    boots a kernel on the console: $(TC_MACHINE) kernel.elf (gnu: inside the container)
#   TC_CONTAINER  not empty: this make has no cross compiler and must repeat itself in the container
#   TC_DEPS       files every target object depends on: a new compiler or level rebuilds everything
#   DK            prefix that runs one command in the container (empty inside it)
#
# A directory uses its own CC, AS, LD, AR, NM if given on the command line, else TC_*.
TC_GOAL := $(.DEFAULT_GOAL)
TC_ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
TOOLCHAIN ?= n2d
export TOOLCHAIN

CROSS ?= riscv64-unknown-elf-
HOSTCC ?= gcc
TC_HBIN := $(TC_ROOT)/build/host/bin
EMU ?= $(or $(N2D_EMU),$(TC_ROOT)/target/release/n2d-emu)

ifeq ($(TOOLCHAIN),n2d)

TDIR := $(TC_ROOT)/build/target-n2d
DK := $(TC_ROOT)/mk/no-container
TC_CONTAINER :=
TC_CC := $(TC_HBIN)/ncc
TC_AS := $(TC_HBIN)/nas
TC_LD := $(TC_HBIN)/nld
TC_AR := $(TC_HBIN)/nar
TC_NM := $(TC_HBIN)/nnm
TC_OBJDUMP := $(TC_HBIN)/ndis
N2D_OPT ?= -O2
TC_OPT := $(N2D_OPT)
TC_LEVELS := $(filter-out $(N2D_OPT),-O0 -O1 -O2)
TC_USER := $(EMU) --user
TC_MACHINE := $(EMU) --fast --kernel
# ncc: headers and libraries of this tree, and never a GNU stage
export NCC_SYSROOT := $(TDIR)
export NCC_TOOLCHAIN := n2d
TC_DEPS := $(addprefix $(TC_HBIN)/,ncc ncpp ncc1 nas nld nar nnm ndis)
# cc/ decides what is out of date; parallel makes take turns. An unchanged program keeps its
# time, so nothing else is rebuilt. Plain `make`: a dry run (-n) only prints it. The outer make's variables (CC, OUT, ...) are not cc/'s.
.PHONY: tc-build
tc-build:
	@mkdir -p $(TC_HBIN)
	@MAKEFLAGS= MAKEOVERRIDES= flock $(TC_HBIN)/.lock make -s --no-print-directory -C $(TC_ROOT)/cc all CC=$(HOSTCC)
$(TC_DEPS): tc-build ;
# the level the tree was built at: another N2D_OPT rebuilds it
TC_STAMP := $(TDIR)/.opt
ifneq ($(shell cat $(TC_STAMP) 2>/dev/null),$(N2D_OPT))
ifeq ($(findstring n,$(filter-out --%,$(firstword -$(MAKEFLAGS)))),)
$(shell mkdir -p $(TDIR) && echo $(N2D_OPT) > $(TC_STAMP))
endif
endif
TC_DEPS += $(TC_STAMP)

else ifeq ($(TOOLCHAIN),gnu)

TDIR := $(TC_ROOT)/build/target
DK := $(if $(shell command -v $(CROSS)gcc 2>/dev/null),,$(TC_ROOT)/tools/dk)
TC_CONTAINER := $(DK)
TC_CC := $(strip $(DK) $(CROSS)gcc)
TC_AS := $(strip $(DK) $(CROSS)as)
TC_LD := $(strip $(DK) $(CROSS)ld)
TC_AR := $(strip $(DK) $(CROSS)ar)
TC_NM := $(strip $(DK) $(CROSS)nm)
TC_OBJDUMP := $(strip $(DK) $(CROSS)objdump)
TC_OPT :=
TC_LEVELS := -O0 -Os
TC_USER := $(strip $(DK) qemu-riscv32)
TC_MACHINE := qemu-system-riscv32 -M virt -cpu rv32,pmp=off,sstc=on -m 128M -bios none \
	-display none -monitor none -chardev stdio,id=c,signal=off -serial chardev:c -kernel
TC_DEPS :=

else
$(error TOOLCHAIN must be n2d or gnu, not '$(TOOLCHAIN)')
endif

.DEFAULT_GOAL := $(TC_GOAL)
