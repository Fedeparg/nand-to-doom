# The desktop: window server, toolkit and programs (docs/PROTOCOL.md).
#
#   all      cross-build against our libc and install into $(ROOTFS) = build/target/root
#   host     the same sources natively with sanitizers, on a simulated screen: build/host/desktop
#            (tests/desktop/desk.py runs them)
#   check    host tests: units, and the whole desktop driven by a script
#   test     check, plus tests/desktop/run: the same on our kernel under n2d-emu
#
# Without the cross toolchain on PATH the target build runs itself in the container (tools/dk).
# Wrap long runs: tools/heavy timeout 600 make -C desktop all
# Toolchain: CC= AS= AR= LD=. GNU by default for the first three (a bootstrap crutch); LD is our nld.
ROOT   := $(abspath ..)
CROSS  ?= riscv64-unknown-elf-
TDIR   := $(ROOT)/build/target
ROOTFS ?= $(TDIR)/root
OBJ    := $(TDIR)/obj/desktop
HDIR   := $(ROOT)/build/host/desktop
TESTS  := $(ROOT)/tests/desktop
.DEFAULT_GOAL := all
.PHONY: all host check test install clean fonts

LIB  := $(patsubst lib/%.c,%,$(wildcard lib/*.c))
WEB  := $(patsubst web/%.c,%,$(wildcard web/*.c))
APPS := $(patsubst apps/%.c,%,$(wildcard apps/*.c))
WM   := main comp panel dev
PROGS := desktop $(APPS)
HDRS := $(wildcard lib/*.h web/*.h wm/*.h)

# ---- fonts: strokes to bitmaps, on the build machine ----
HOSTCC ?= gcc
FONTDIR := $(ROOT)/build/host/desktop/fonts
$(FONTDIR)/.done: font/mkfont.c font/glyphs.txt
	@mkdir -p $(FONTDIR)
	$(HOSTCC) -std=c99 -pedantic -Wall -Wextra -Werror -O2 font/mkfont.c -o $(HDIR)/mkfont -lm
	$(HDIR)/mkfont font/glyphs.txt $(FONTDIR)
	@touch $@
fonts: $(FONTDIR)/.done

# ---- host build ----
SAN ?= -fsanitize=address,undefined -fno-sanitize-recover=all
HCFLAGS := -std=c99 -pedantic -Wall -Wextra -Werror -funsigned-char -g -O1 $(SAN) -include $(TESTS)/host/compat.h
HOBJ := $(HDIR)/obj
HBIN := $(HDIR)/bin
HLIB := $(LIB:%=$(HOBJ)/lib/%.o) $(WEB:%=$(HOBJ)/web/%.o) $(HOBJ)/compat.o

host: fonts $(PROGS:%=$(HBIN)/%) $(HBIN)/unit

$(HOBJ)/%.o: %.c $(HDRS) $(TESTS)/host/compat.h
	@mkdir -p $(@D)
	$(HOSTCC) $(HCFLAGS) -c $< -o $@
$(HOBJ)/%.o: $(TESTS)/host/%.c $(HDRS) $(TESTS)/host/compat.h
	@mkdir -p $(@D)
	$(HOSTCC) $(HCFLAGS) -c $< -o $@
$(HOBJ)/libdesk.a: $(HLIB)
	@rm -f $@
	ar rcs $@ $^
$(HBIN)/desktop: $(HOBJ)/wm/main.o $(HOBJ)/wm/comp.o $(HOBJ)/wm/panel.o $(HOBJ)/dev.o $(HOBJ)/libdesk.a
	@mkdir -p $(@D)
	$(HOSTCC) $(SAN) $^ -lutil -o $@
$(HBIN)/unit: $(HOBJ)/unit.o $(HOBJ)/libdesk.a
	@mkdir -p $(@D)
	$(HOSTCC) $(SAN) $^ -lutil -o $@
$(HBIN)/%: $(HOBJ)/apps/%.o $(HOBJ)/libdesk.a
	@mkdir -p $(@D)
	$(HOSTCC) $(SAN) $^ -lutil -o $@
.SECONDARY: $(APPS:%=$(HOBJ)/apps/%.o) $(APPS:%=$(OBJ)/apps/%.o)

check: host
	python3 -I $(TESTS)/host.py $(HDIR)

test:
	$(MAKE) check
	$(MAKE) install
	python3 -I $(TESTS)/run

# ---- target build ----
ifeq ($(shell command -v $(CROSS)gcc),)

all install: fonts
	$(ROOT)/tools/dk make -j3 -C $(CURDIR) $(MAKEOVERRIDES) $@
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
CFLAGS    ?= $(ARCHFLAGS) -std=c99 -O2 $(GCCFLAGS)
ifneq ($(findstring $(CROSS),$(LD)),)
LDFLAGS ?= -m elf32lriscv -z separate-code -s
endif
CRT0 := $(TDIR)/lib/crt0.o
LIBS := $(TDIR)/lib/libc.a $(TDIR)/lib/librt.a $(TDIR)/lib/libc.a
LDDEP := $(filter $(NLD),$(LD))
TLIB := $(OBJ)/libdesk.a
BIN  := $(OBJ)/bin

all: install

$(TDIR)/.libc-built: $(shell find $(ROOT)/libc -name '*.[chS]')
	$(MAKE) -C $(ROOT)/libc all CC="$(CC)" AS="$(AS)" AR="$(AR)"
	touch $@
$(OBJ)/%.o: %.c $(HDRS) $(TDIR)/.libc-built
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -I$(TDIR)/include -c $< -o $@
$(NLD): $(wildcard $(ROOT)/cc/ld/*.[ch]) $(wildcard $(ROOT)/cc/as/*.h $(ROOT)/cc/ar/*.h)
	$(MAKE) -C $(ROOT)/cc/ld OUT=$(OBJ)/tools CC=$(HOSTCC) CFLAGS=-O2 all
$(TLIB): $(LIB:%=$(OBJ)/lib/%.o) $(WEB:%=$(OBJ)/web/%.o)
	@rm -f $@
	$(AR) rcs $@ $^

link = @mkdir -p $(@D); echo "LD $@"; \
       $(LD) $(LDFLAGS) -Ttext=0x10000 -e _start -o $@ $(CRT0) $(filter %.o,$^) $(TLIB) $(LIBS) && chmod 755 $@
$(BIN)/desktop: $(WM:%=$(OBJ)/wm/%.o) $(TLIB) $(LDDEP)
	$(link)
$(BIN)/%: $(OBJ)/apps/%.o $(TLIB) $(LDDEP)
	$(link)

install: $(PROGS:%=$(BIN)/%) fonts
	mkdir -p $(ROOTFS)/bin $(ROOTFS)/etc $(ROOTFS)/usr/share/fonts
	cp $(PROGS:%=$(BIN)/%) $(ROOTFS)/bin/
	cp etc/desktop.conf $(ROOTFS)/etc/
	cp $(FONTDIR)/*.nf $(ROOTFS)/usr/share/fonts/
endif

clean:
	rm -rf $(OBJ) $(HDIR)
