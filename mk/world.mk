# The whole system from its own source, with one toolchain: what the system runs to
# rebuild itself, and what the host runs to make the first generation.
#
#   cd /usr/src && make world              inside the machine
#   make -f mk/world.mk T=build/host/bin/  on the host, from the top of the source tree
#
#   T     where the tools that build are, with the slash at the end (default /bin/).
#         Nothing that this makefile builds is run by it: a generation is the work of
#         the one before.
#   OUT   output directory (default build/world). $(OUT)/root is a complete root
#         file system: bin/, usr/include, usr/lib, etc/, home/, and in boot/ the
#         kernel and the ROM. $(OUT)/obj holds the objects.
#   OPT   optimisation level (default -O2)
#
# `install` (inside the machine, after `world`) replaces the running system by $(OUT)/root:
# the programs, the libraries, and the kernel in the boot sectors of $(DISK). The next boot
# runs it. The ROM is not on the disk: boot/rom.bin is what the machine has to be given.
#
# Every path is relative to the top of the source tree and every list of files is
# sorted, so the output depends only on the source, OPT and the tools. Sources are
# found by name: a new file joins its library, its program or the kernel by being
# there. It must stay within what our own make understands (user/make), and GNU make.
T   ?= /bin/
OUT ?= build/world
OPT ?= -O2

O    := $(OUT)/obj
ROOT := $(OUT)/root
BIN  := $(ROOT)/bin
LIB  := $(ROOT)/usr/lib
INC  := $(ROOT)/usr/include
BOOT := $(ROOT)/boot
FONTS := $(ROOT)/usr/share/fonts
SHELL := /bin/sh

NCC_SYSROOT := $(ROOT)/usr
NCC_TOOLCHAIN := n2d
export NCC_SYSROOT NCC_TOOLCHAIN

CC := $(T)ncc
# freestanding code: the libraries and the kernel
FREE := $(CC) $(OPT) -nostdinc
# programs: headers and libraries of the generation being built
HOSTED := $(CC) $(OPT)
AR := $(T)nar
LD := $(T)nld
objects = $(patsubst %.c,$(O)/%.o,$(1))

.PHONY: world headers libs toolchain kernel rom fs userland desktop doom files
world: headers libs toolchain kernel rom fs userland desktop doom files

all_dirs := cc/driver cc/cpp cc/ncc1 cc/as cc/ld cc/ar libc/src libc/rt libc/math kernel/tools \
	rom fs/tools user/lib user/bin user/sh user/make user/init user/mini \
	desktop/lib desktop/web desktop/apps desktop/wm desktop/font ports/doom/game
DIRS := $(all_dirs:%=$(O)/%) $(BIN) $(LIB) $(INC) $(BOOT) $(FONTS)
$(DIRS):
	@mkdir -p $@

# ---- headers ----
INC_STAMP := $(O)/.headers
headers: $(INC_STAMP)
$(INC_STAMP): $(wildcard libc/include/*.h libc/include/*/*.h include/n2d/*.h) | $(DIRS)
	@echo "== headers"
	@cp -r libc/include/. $(INC)/
	@mkdir -p $(INC)/n2d
	@cp include/n2d/*.h $(INC)/n2d/
	@touch $@

# ---- libraries ----
LIBC_C := $(sort $(wildcard libc/src/*.c))
LIBC_S := $(filter-out libc/src/crt0.S,$(sort $(wildcard libc/src/*.S)))
LIBC_O := $(LIBC_C:%.c=$(O)/%.o) $(LIBC_S:%.S=$(O)/%.o)
RT_O   := $(call objects,$(sort $(wildcard libc/rt/*.c)))
MATH_O := $(call objects,$(sort $(wildcard libc/math/*.c)))
LIBS   := $(LIB)/crt0.o $(LIB)/libc.a $(LIB)/librt.a $(LIB)/libm.a

libs: $(LIBS)
$(LIBC_O) $(O)/libc/src/crt0.o: $(wildcard libc/src/*.h) $(INC_STAMP) | $(DIRS)
$(O)/libc/src/%.o: libc/src/%.c
	@echo "CC $<"
	@$(FREE) -Ilibc/include -Iinclude -c $< -o $@
$(O)/libc/src/%.o: libc/src/%.S
	@echo "AS $<"
	@$(FREE) -Ilibc/include -Iinclude -c $< -o $@
$(RT_O): $(wildcard libc/rt/*.h) | $(DIRS)
$(O)/libc/rt/%.o: libc/rt/%.c
	@echo "CC $<"
	@$(FREE) -c $< -o $@
$(MATH_O): $(wildcard libc/math/*.h) | $(DIRS)
$(O)/libc/math/%.o: libc/math/%.c
	@echo "CC $<"
	@$(FREE) -c $< -o $@
$(LIB)/crt0.o: $(O)/libc/src/crt0.o
	@cp $< $@
define archive
	@echo "AR $@"
	@rm -f $@
	@$(AR) rcs $@ $^
endef
$(LIB)/libc.a: $(LIBC_O)
	$(archive)
$(LIB)/librt.a: $(RT_O)
	$(archive)
$(LIB)/libm.a: $(MATH_O)
	$(archive)

# ---- toolchain ----
# a program: its objects, then its own archives, then libc and librt
define program
	@echo "LD $@"
	@$(CC) -o $@ $(filter-out $(LIBS),$^)
endef

NCPP_O := $(call objects,$(sort $(wildcard cc/cpp/*.c)))
NCC1_O := $(call objects,$(sort $(wildcard cc/ncc1/*.c)))
NAS_O  := $(call objects,$(filter-out cc/as/ndis.c,$(sort $(wildcard cc/as/*.c))))
NDIS_O := $(call objects,cc/as/ndis.c cc/as/isa.c)
NLD_O  := $(call objects,$(sort $(wildcard cc/ld/*.c)))
# one program per file: nar, nnm
ARPROG := $(patsubst cc/ar/%.c,%,$(sort $(wildcard cc/ar/*.c)))
CC_O   := $(sort $(O)/cc/driver/ncc.o $(NCPP_O) $(NCC1_O) $(NAS_O) $(NDIS_O) $(NLD_O) $(ARPROG:%=$(O)/cc/ar/%.o))

toolchain: $(addprefix $(BIN)/,ncc ncpp ncc1 nas ndis nld $(ARPROG))
$(CC_O): $(wildcard cc/*/*.h) $(INC_STAMP) | $(DIRS)
$(O)/cc/%.o: cc/%.c
	@echo "CC $<"
	@$(HOSTED) -c $< -o $@
$(BIN)/ncc: $(O)/cc/driver/ncc.o $(LIBS)
	$(program)
$(BIN)/ncpp: $(NCPP_O) $(LIBS)
	$(program)
$(BIN)/ncc1: $(NCC1_O) $(LIBS)
	$(program)
$(BIN)/nas: $(NAS_O) $(LIBS)
	$(program)
$(BIN)/ndis: $(NDIS_O) $(LIBS)
	$(program)
$(BIN)/nld: $(NLD_O) $(LIBS)
	$(program)
$(ARPROG:%=$(BIN)/%): $(BIN)/%: $(O)/cc/ar/%.o $(LIBS)
	$(program)

# ---- userland ----
USERLIB   := $(O)/user/libuser.a
USERLIB_O := $(call objects,$(sort $(wildcard user/lib/*.c)))
UTILS     := $(patsubst user/bin/%.c,%,$(sort $(wildcard user/bin/*.c)))
SH_O      := $(call objects,$(sort $(wildcard user/sh/*.c)))
USER_O    := $(USERLIB_O) $(UTILS:%=$(O)/user/bin/%.o) $(SH_O) $(O)/user/make/make.o $(O)/user/init/init.o

userland: $(addprefix $(BIN)/,$(UTILS) sh make init reboot less) $(O)/user/.bracket
$(USER_O): $(wildcard user/lib/*.h user/sh/*.h) $(INC_STAMP) | $(DIRS)
$(O)/user/%.o: user/%.c
	@echo "CC $<"
	@$(HOSTED) -Iuser/lib -Iuser/sh -c $< -o $@
$(USERLIB): $(USERLIB_O)
	$(archive)
$(UTILS:%=$(BIN)/%): $(BIN)/%: $(O)/user/bin/%.o $(USERLIB) $(LIBS)
	$(program)
$(BIN)/sh: $(SH_O) $(USERLIB) $(LIBS)
	$(program)
$(BIN)/make: $(O)/user/make/make.o $(USERLIB) $(LIBS)
	$(program)
$(BIN)/init: $(O)/user/init/init.o $(USERLIB) $(LIBS)
	$(program)
# second names. "[" is a pattern character, so a stamp stands for it.
$(O)/user/.bracket: $(BIN)/test
	@cp $< "$(BIN)/["
	@touch $@
$(BIN)/reboot: $(BIN)/poweroff
	@cp $< $@
$(BIN)/less: $(BIN)/more
	@cp $< $@

files: | $(DIRS)
	@echo "== files"
	@mkdir -p $(ROOT)/etc $(ROOT)/home $(ROOT)/tmp $(ROOT)/usr/src
	@cp user/etc/* $(ROOT)/etc/
	@cp -r user/home/. $(ROOT)/home/
	@chmod 755 $(ROOT)/home/*.sh
	@mkdir -p $(ROOT)/usr/share/desktop
	@cp desktop/etc/desktop.conf $(ROOT)/etc/
	@cp desktop/etc/start.html $(ROOT)/usr/share/desktop/

# ---- desktop ----
DESKLIB   := $(O)/desktop/libdesk.a
DESKLIB_O := $(call objects,$(sort $(wildcard desktop/lib/*.c)) $(sort $(wildcard desktop/web/*.c)))
APPS      := $(patsubst desktop/apps/%.c,%,$(sort $(wildcard desktop/apps/*.c)))
WM_O      := $(call objects,$(sort $(wildcard desktop/wm/*.c)))

desktop: $(addprefix $(BIN)/,desktop $(APPS) mkfont) $(O)/desktop/.fonts
$(DESKLIB_O) $(APPS:%=$(O)/desktop/apps/%.o) $(WM_O) $(O)/desktop/font/mkfont.o: \
		$(wildcard desktop/*/*.h) $(INC_STAMP) | $(DIRS)
$(O)/desktop/%.o: desktop/%.c
	@echo "CC $<"
	@$(HOSTED) -c $< -o $@
$(DESKLIB): $(DESKLIB_O)
	$(archive)
$(BIN)/desktop: $(WM_O) $(DESKLIB) $(LIBS)
	$(program)
$(APPS:%=$(BIN)/%): $(BIN)/%: $(O)/desktop/apps/%.o $(DESKLIB) $(LIBS)
	$(program)
$(BIN)/mkfont: $(O)/desktop/font/mkfont.o $(LIBS)
	@echo "LD $@"
	@$(CC) -o $@ $< -L$(LIB) -lm
$(O)/desktop/.fonts: desktop/font/glyphs.txt | $(DIRS)
	@echo "MKFONT $(FONTS)"
	@$(T)mkfont desktop/font/glyphs.txt $(FONTS)
	@touch $@

# ---- Doom ----
# The game is third party and not in the repository: it is built if somebody has put its
# patched sources (ports/doom/README.md) in ports/doom/game.
GAME_C := $(sort $(wildcard ports/doom/game/*.c))
ifneq ($(GAME_C),)
GAME_O := $(call objects,$(GAME_C))
GLUE_O := $(addprefix $(O)/ports/doom/,doomgeneric_n2d.o n2d_check.o n2d_music.o n2d_sound.o)
DOOMCC := $(HOSTED) -DCMAP256 -DDOOMGENERIC_RESX=320 -DDOOMGENERIC_RESY=200 -DFEATURE_SOUND -DNORMALUNIX \
	-Iports/doom/include '-DDOOM_CONFIG_DIR="/home/doom/"'
doom: $(BIN)/doom
$(GAME_O) $(GLUE_O): $(wildcard ports/doom/*.h ports/doom/game/*.h) $(INC_STAMP) | $(DIRS)
$(GAME_O): $(O)/%.o: %.c
	@echo "CC $<"
	@$(DOOMCC) -w -c $< -o $@
$(GLUE_O): $(O)/%.o: %.c
	@echo "CC $<"
	@$(DOOMCC) -Iports/doom/game -c $< -o $@
$(BIN)/doom: $(GAME_O) $(GLUE_O) $(LIBS)
	@echo "LD $@"
	@$(CC) -o $@ $(GAME_O) $(GLUE_O) -L$(LIB) -lm
else
doom:
endif

# ---- file system and image tools ----
N2FS    := cache inode dir ops super check
FSLIB   := $(O)/fs/libn2fs.a
FSLIB_O := $(N2FS:%=$(O)/fs/%.o)
FSTOOL_O := $(call objects,$(sort $(wildcard fs/tools/*.c)))
IMGTOOLS := $(patsubst kernel/tools/%.c,%,$(sort $(wildcard kernel/tools/*.c)))

fs: $(addprefix $(BIN)/,mkfs.n2fs fsck.n2fs n2fs-tool $(IMGTOOLS))
$(FSLIB_O) $(FSTOOL_O): $(wildcard fs/*.h fs/tools/*.h) $(INC_STAMP) | $(DIRS)
$(O)/fs/%.o: fs/%.c
	@echo "CC $<"
	@$(HOSTED) -DNO_SYMLINKS -c $< -o $@
$(FSLIB): $(FSLIB_O)
	$(archive)
$(BIN)/mkfs.n2fs: $(addprefix $(O)/fs/tools/,mkfs.o common.o copy.o hostdir.o) $(FSLIB) $(LIBS)
	$(program)
$(BIN)/fsck.n2fs: $(addprefix $(O)/fs/tools/,fsck.o common.o) $(FSLIB) $(LIBS)
	$(program)
$(BIN)/n2fs-tool: $(addprefix $(O)/fs/tools/,n2fs-tool.o common.o copy.o hostdir.o) $(FSLIB) $(LIBS)
	$(program)
$(IMGTOOLS:%=$(O)/kernel/tools/%.o): $(INC_STAMP) | $(DIRS)
$(O)/kernel/tools/%.o: kernel/tools/%.c
	@echo "CC $<"
	@$(HOSTED) -c $< -o $@
$(IMGTOOLS:%=$(BIN)/%): $(BIN)/%: $(O)/kernel/tools/%.o $(LIBS)
	$(program)

# ---- kernel ----
# entry.S first: execution starts at the first byte of .text. trap.S and trap.c would
# collide, hence _s.
K      := $(O)/kernel
KSRC_S := entry.S $(filter-out entry.S,$(notdir $(sort $(wildcard kernel/*.S))))
KSRC_C := $(filter-out n2fs_none.c,$(notdir $(sort $(wildcard kernel/*.c))))
KNET   := $(notdir $(sort $(wildcard net/*.c)))
KOBJ_S := $(KSRC_S:%.S=$(K)/%_s.o)
KOBJ_C := $(KSRC_C:%.c=$(K)/%.o)
KOBJ_X := $(N2FS:%=$(K)/fs_%.o) $(K)/rt_int64.o $(K)/rt_bits.o $(KNET:%.c=$(K)/net_%.o)
KOBJ   := $(KOBJ_S) $(KOBJ_C) $(KOBJ_X)
KCC    := $(FREE) -Iinclude -Ifs -Ilibc/include
# the test programs that travel in the kernel (used when there is no disk to boot from)
M      := $(O)/user/mini
MINI   := init sh echo cat ls hello ktest ttytest intest nettest fuzz
MINI_L := $(addprefix $(M)/,start.o lib.o fmt.o util.o string.o)
MINI_K := ktest fuzz
TREE   := bin/ dev/ etc/ home/ tmp/ $(foreach p,$(MINI),bin/$(p)=$(M)/$(p)) \
	etc/motd=kernel/initrd/motd etc/hello.sh=kernel/initrd/hello.sh bin/script=kernel/initrd/script.sh

kernel: $(BOOT)/kernel.elf
$(KOBJ): $(wildcard kernel/*.h include/n2d/*.h fs/*.h net/*.h) | $(DIRS)
$(KOBJ_S): $(K)/%_s.o: kernel/%.S
	@echo "AS $<"
	@$(KCC) -c $< -o $@
$(KOBJ_C): $(K)/%.o: kernel/%.c
	@echo "CC $<"
	@$(KCC) -c $< -o $@
$(N2FS:%=$(K)/fs_%.o): $(K)/fs_%.o: fs/%.c
	@echo "CC $< (kernel)"
	@$(KCC) -c $< -o $@
$(K)/rt_int64.o $(K)/rt_bits.o: $(K)/rt_%.o: libc/rt/%.c
	@echo "CC $< (kernel)"
	@$(KCC) -c $< -o $@
$(KNET:%.c=$(K)/net_%.o): $(K)/net_%.o: net/%.c
	@echo "CC $< (kernel)"
	@$(KCC) -c $< -o $@
$(MINI:%=$(M)/%.o) $(M)/lib.o: $(M)/%.o: user/mini/%.c user/mini/mini.h | $(DIRS)
	@echo "CC $<"
	@$(KCC) -c $< -o $@
$(M)/start.o $(M)/kasm.o: $(M)/%.o: user/mini/%.S | $(DIRS)
	@echo "AS $<"
	@$(KCC) -c $< -o $@
$(M)/fmt.o $(M)/util.o: $(M)/%.o: kernel/%.c | $(DIRS)
	@echo "CC $< (mini)"
	@$(KCC) -c $< -o $@
$(M)/string.o: kernel/string.S | $(DIRS)
	@echo "AS $< (mini)"
	@$(KCC) -c $< -o $@
$(patsubst %,$(M)/%,$(filter-out $(MINI_K),$(MINI))): $(M)/%: $(M)/%.o $(MINI_L)
	@echo "LD $@"
	@$(LD) -Ttext=0x10000 -e _start -o $@ $(MINI_L) $<
$(MINI_K:%=$(M)/%): $(M)/%: $(M)/%.o $(M)/kasm.o $(MINI_L)
	@echo "LD $@"
	@$(LD) -Ttext=0x10000 -e _start -o $@ $(MINI_L) $< $(M)/kasm.o
$(K)/initrd-shell.s: $(MINI:%=$(M)/%) $(wildcard kernel/initrd/*)
	@echo "MKINITRD $@"
	@$(T)mkinitrd -s -o $@ $(TREE)
$(K)/initrd-shell.o: $(K)/initrd-shell.s
	@echo "AS $<"
	@$(FREE) -c $< -o $@
$(BOOT)/kernel.elf: $(KOBJ) $(K)/initrd-shell.o
	@echo "LD $@"
	@$(LD) -Ttext=0x80000000 -e _start -o $@ $^

# ---- boot ROM ----
rom: $(BOOT)/rom.bin
$(O)/rom/start.o: rom/start.S include/n2d/defs.h | $(DIRS)
	@echo "AS $<"
	@$(FREE) -Iinclude -c $< -o $@
$(O)/rom/rom.o: rom/rom.c include/n2d/defs.h | $(DIRS)
	@echo "CC $<"
	@$(FREE) -Iinclude -c $< -o $@
$(O)/rom/rom.elf: $(O)/rom/start.o $(O)/rom/rom.o
	@echo "LD $@"
	@$(LD) -Ttext=0x1000 -e _start -o $@ $^
$(BOOT)/rom.bin: $(O)/rom/rom.elf
	@echo "BIN $@"
	@$(T)elf2bin 0x1000 0x10000 $< $@

# ---- installation ----
# A new file is renamed over the old one, never written into it: some are running.
DISK ?= /dev/disk0
DEST ?=
.PHONY: install
install:
	@test -f $(BOOT)/kernel.elf && test -f $(BOOT)/rom.bin && test -x $(BIN)/ncc1
	@echo "== install"
	@mkdir -p $(DEST)/bin $(DEST)/boot $(DEST)/usr/lib $(DEST)/usr/share/fonts
	@cp -r $(INC) $(DEST)/usr/
	@for f in $(BIN)/* $(BOOT)/* $(LIB)/* $(FONTS)/*; do \
	  to="$(DEST)$${f#$(ROOT)}"; \
	  cp "$$f" "$$to.new" && mv -f "$$to.new" "$$to" || exit 1; \
	done
	@$(BIN)/mkdisk -k $(BOOT)/kernel.elf -u $(DISK)
	@sync
