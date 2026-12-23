# Doom (doomgeneric) for the N2D system, plus the same game for the host as the
# reference of the demo comparison. The game's source and data are third party
# (tools/third_party/fetch doomgeneric freedoom) and are never committed: they
# are copied to build/ports/doom, patched there and compiled together with the
# adaptation layer in this directory.
#   all      build/target/ports/doom/doom and build/host/ports/doom/doom-ref
#   install  the program and the WAD into $(ROOTFS) (build/target/root)
#   check    builds everything and compares a short demo without a kernel
#   test     tests/doom/run: the full comparison on our kernel
# Toolchain: CC= (GNU cross compiler, through tools/dk when it is not on PATH:
# a bootstrap crutch); LD=nld (ours) or gnu.
# Nothing here calls tools/heavy: wrap the whole make in it.
TOP := $(abspath ../..)
.DEFAULT_GOAL := all
.PHONY: all check test clean install target host src libc objects link

GITDIR := $(shell git rev-parse --path-format=absolute --git-common-dir 2>/dev/null)
THIRD_PARTY ?= $(or $(N2D_THIRD_PARTY),$(patsubst %/,%,$(dir $(GITDIR)))/third_party)
DG := $(THIRD_PARTY)/doomgeneric/doomgeneric
WAD ?= $(THIRD_PARTY)/freedoom/freedoom1.wad

ifeq ($(wildcard $(DG)/doomgeneric.h),)
all check test install:
	@echo "SKIP doom: no source at $(DG) (tools/third_party/fetch doomgeneric freedoom)"
clean:
	rm -rf $(TOP)/build/ports/doom
else

TDIR := $(TOP)/build/target
SRC := $(TOP)/build/ports/doom/src
TOBJ := $(TDIR)/ports/doom
HOBJ := $(TOP)/build/host/ports/doom
ROOTFS ?= $(TDIR)/root
CROSS ?= riscv64-unknown-elf-
HOSTCC ?= gcc
OPT ?= -O2
DK := $(if $(shell command -v $(CROSS)gcc 2>/dev/null),,$(TOP)/tools/dk)

# The game's files (doomgeneric's own list without its backends)
GAME := dummy am_map doomdef doomstat dstrings d_event d_items d_iwad d_loop d_main d_mode d_net \
	f_finale f_wipe g_game hu_lib hu_stuff info i_cdmus i_endoom i_joystick i_scale i_sound i_system \
	i_timer memio m_argv m_bbox m_cheat m_config m_controls m_fixed m_menu m_misc m_random p_ceilng \
	p_doors p_enemy p_floor p_inter p_lights p_map p_maputl p_mobj p_plats p_pspr p_saveg p_setup \
	p_sight p_spec p_switch p_telept p_tick p_user r_bsp r_data r_draw r_main r_plane r_segs r_sky \
	r_things sha1 sounds statdump st_lib st_stuff s_sound tables v_video wi_stuff w_checksum w_file \
	w_main w_wad z_zone w_file_stdc i_input i_video doomgeneric
GLUE := n2d_check n2d_sound n2d_music
PATCHES := $(sort $(wildcard patches/*.patch))
HDRS := $(wildcard *.h include/*.h)

# 320x200 paletted output: the backend does the only conversion (see its header)
DEFS := -DCMAP256 -DDOOMGENERIC_RESX=320 -DDOOMGENERIC_RESY=200 -DFEATURE_SOUND -DNORMALUNIX
# The game counts on wrapping integers and on type punning.
SEM := -fwrapv -fno-strict-aliasing
WARN := -std=c99 -pedantic -Wall -Wextra -Werror
ARCHFLAGS ?= -march=rv32ima_zicsr_zifencei -mabi=ilp32 -mno-relax -msmall-data-limit=0 -fno-reorder-functions
TFLAGS := $(ARCHFLAGS) -ffreestanding -fno-builtin -nostdinc -isystem $(TOP)/libc/include \
	-isystem $(TOP)/include $(OPT) $(SEM) $(DEFS) -Iinclude -DDOOM_CONFIG_DIR='"/home/doom/"'
HFLAGS := -O2 $(SEM) $(DEFS) -Iinclude
ifeq ($(origin CC),default)
CC := $(CROSS)gcc
endif

all: target host

# ---- patched copy of the source ----
$(SRC)/.stamp: $(PATCHES) $(DG)/doomgeneric.h
	rm -rf $(SRC)
	mkdir -p $(SRC)
	cp $(DG)/*.c $(DG)/*.h $(SRC)
	chmod u+w $(SRC)/*
	set -e; for p in $(abspath $(PATCHES)); do patch -s -p1 -d $(SRC) <$$p; done
	touch $@
src: $(SRC)/.stamp

# ---- host reference ----
HOSTOBJS := $(GAME:%=$(HOBJ)/%.o) $(GLUE:%=$(HOBJ)/%.o) $(HOBJ)/n2d_host.o
host: $(HOBJ)/doom-ref
$(HOBJ)/doom-ref: $(HOSTOBJS)
	@$(HOSTCC) -o $@ $^ -lm
$(HOBJ) $(TOBJ):
	mkdir -p $@
$(GAME:%=$(HOBJ)/%.o): $(HOBJ)/%.o: $(SRC)/.stamp $(HDRS) | $(HOBJ)
	@$(HOSTCC) -w $(HFLAGS) -c $(SRC)/$*.c -o $@
$(HOBJ)/%.o: %.c $(SRC)/.stamp $(HDRS) | $(HOBJ)
	$(HOSTCC) $(WARN) -D_POSIX_C_SOURCE=200809L $(HFLAGS) -isystem $(SRC) -c $< -o $@

# ---- target ----
TARGETOBJS := $(GAME:%=$(TOBJ)/%.o) $(GLUE:%=$(TOBJ)/%.o) $(TOBJ)/doomgeneric_n2d.o
LIBS := $(addprefix $(TDIR)/lib/,crt0.o libc.a libm.a librt.a)
LD ?= nld
ifneq ($(filter default nld,$(origin LD) $(LD)),)
NLD := $(TOP)/build/host/bin/nld
LINK = $(NLD) -static -Ttext=0x10000 -e _start -Map=$@.map -o $@
LINKER := $(NLD)
$(NLD): $(wildcard $(TOP)/cc/ld/*.c $(TOP)/cc/ld/*.h)
	$(MAKE) -C $(TOP)/cc/ld all
else
LINK = $(DK) $(CROSS)ld -m elf32lriscv -z separate-code -Ttext=0x10000 -e _start -Map=$@.map -o $@
endif

# One container for the whole build of the objects instead of one per file; the
# second make then finds them up to date and links.
target: $(SRC)/.stamp $(LINKER)
ifneq ($(DK),)
	$(DK) $(MAKE) --no-print-directory -C $(CURDIR) THIRD_PARTY=$(THIRD_PARTY) OPT='$(OPT)' objects
else
	$(MAKE) --no-print-directory objects
endif
	$(MAKE) --no-print-directory link
link: $(TOBJ)/doom
$(TOBJ)/doom: $(LIBS) $(TARGETOBJS)
	@echo link $@
	@$(LINK) $(firstword $(LIBS)) $(TARGETOBJS) $(wordlist 2,4,$(LIBS))
	@chmod 755 $@
objects: libc $(TARGETOBJS)
libc:
	$(MAKE) -C $(TOP)/libc all
$(GAME:%=$(TOBJ)/%.o): $(TOBJ)/%.o: $(SRC)/.stamp $(HDRS) | $(TOBJ)
	@$(CC) -w -std=gnu99 $(TFLAGS) -c $(SRC)/$*.c -o $@
$(TOBJ)/%.o: %.c $(SRC)/.stamp $(HDRS) | $(TOBJ)
	$(CC) $(WARN) $(TFLAGS) -isystem $(SRC) -c $< -o $@

# ---- for the image builders ----
ifeq ($(wildcard $(WAD)),)
install:
	@echo "SKIP doom: no game data at $(WAD) (tools/third_party/fetch freedoom)"
else
install: target
	mkdir -p $(ROOTFS)/bin $(ROOTFS)/home $(ROOTFS)/usr/share/doom
	cp $(TOBJ)/doom $(ROOTFS)/bin/doom
	cp $(WAD) $(ROOTFS)/usr/share/doom/$(notdir $(WAD))
	cp $(THIRD_PARTY)/freedoom/COPYING.txt $(ROOTFS)/usr/share/doom/COPYING.freedoom
	cp $(THIRD_PARTY)/doomgeneric/LICENSE $(ROOTFS)/usr/share/doom/COPYING.doom
endif

# ---- tests ----
EMU ?= $(or $(N2D_EMU),$(TOP)/target/release/n2d-emu)
RUN := N2D_EMU=$(abspath $(EMU)) N2D_THIRD_PARTY=$(THIRD_PARTY) $(TOP)/tests/doom/run
ifeq ($(wildcard $(EMU)),)
check test: all
	@echo "SKIP doom tests: no emulator at $(EMU)"
else
MUSICTEST := $(HOBJ)/music-test
$(MUSICTEST): $(TOP)/tests/doom/music.c n2d_music.c n2d_music.h | $(HOBJ)
	$(HOSTCC) $(WARN) -O2 -g -fsanitize=address,undefined -fno-sanitize-recover=all $(filter %.c,$^) -lm -o $@
check: all $(MUSICTEST)
	$(MUSICTEST) $(WAD)
	$(RUN) --user --demos 4
test: all
	$(MAKE) -C $(TOP)/kernel all
	$(MAKE) -C $(TOP)/fs all
	$(RUN)
endif

clean:
	rm -rf $(SRC) $(TOBJ) $(HOBJ) $(TOP)/build/doom-test

endif
