#---------------------------------------------------------------------------------
# smw3ds: Nintendo 3DS build (devkitARM + libctru + citro2d/citro3d)
#
#   make            build smw3ds.3dsx
#   make cia        also build smw3ds.cia (needs CIA_TOOLS, BANNER_PNG, BANNER_WAV; see below)
#   make ROMFS=dir  with that folder inside the .3dsx and .cia (the game data; see below)
#   make clean
#
# Without devkitPro installed locally, use tools/build-3ds.sh from the repo root,
# which runs this Makefile inside the official devkitpro/devkitarm container.
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/3ds_rules

#---------------------------------------------------------------------------------
# ROOT is the repository root, relative to this Makefile.
#---------------------------------------------------------------------------------
ROOT		:=	../../..
TARGET		:=	smw3ds
BUILD		:=	build
ifeq ($(PROFILE),1)
# Profiling builds go to their own folder and file, so they never mix with normal ones.
TARGET		:=	smw3ds-profile
BUILD		:=	build-profile
endif
ifeq ($(COMPARE),1)
# Debug build comparing the GPU renderer against the CPU renderer (see main_3ds.c).
TARGET		:=	smw3ds-compare
BUILD		:=	build-compare
endif
ifneq ($(TEST_LEVEL),)
# Test build: on the overworld, Yoshi's Island 1 and 2 enter level $(TEST_LEVEL) instead
# (level number, e.g. 0x009 = Donut Plains 2; see test_level.h). Used by tools/emu-test.sh.
# Combines with COMPARE=1 / PROFILE=1 (smw3ds-compare-testlevel-0x1F6, ...).
TARGET		:=	$(TARGET)-testlevel-$(TEST_LEVEL)
BUILD		:=	$(BUILD)-testlevel-$(TEST_LEVEL)
endif
ifeq ($(TEST_EXIT),1)
# Test build: 2 s into any level, take its normal exit (see test_level.h), so the
# overworld plays that level's path reveal. Used by tools/emu-test.sh event.
TARGET		:=	smw3ds-testexit
BUILD		:=	build-testexit
endif
ifeq ($(TEST_EXIT),2)
# The same through the goal tape (walk, palette fade, closing circle): emu-test.sh goal.
TARGET		:=	smw3ds-testgoal
BUILD		:=	build-testgoal
endif
ifneq ($(filter 3 4 11 12,$(TEST_EXIT)),)
# Straight to the ending: enemy roll call (3), credits cinema (4), Yoshi's House (11) or
# THE END (12): emu-test.sh credits.
TARGET		:=	smw3ds-testending$(TEST_EXIT)
BUILD		:=	build-testending$(TEST_EXIT)
endif
ifeq ($(TEST_EXIT),5)
# A message box opens 2 s into the level (a button closes it): emu-test.sh msgbox.
TARGET		:=	smw3ds-testmessage
BUILD		:=	build-testmessage
endif
ifeq ($(TEST_EXIT),6)
# A key enters a keyhole 2 s into the level (window, secret exit): emu-test.sh keyhole.
TARGET		:=	smw3ds-testkeyhole
BUILD		:=	build-testkeyhole
endif
ifeq ($(TEST_EXIT),8)
# Straight to castle TEST_CUTSCENE's (1-7) cutscene: emu-test.sh credits CREDITS=castle.
TEST_CUTSCENE	?=	1
TARGET		:=	smw3ds-testcutscene$(TEST_CUTSCENE)
BUILD		:=	build-testcutscene$(TEST_CUTSCENE)
CFLAGS_TEST_CUTSCENE := -DSMW3DS_TEST_CUTSCENE=$(TEST_CUTSCENE)
endif
ifeq ($(TEST_EXIT),9)
# Bowser is hit in each phase until the battle ends (with TEST_LEVEL=0x1C7): emu-test.sh bowser.
TARGET		:=	smw3ds-testbowser
BUILD		:=	build-testbowser
endif
ifeq ($(TEST_EXIT),7)
# The save prompt opens on the overworld (Mario standing still 1 s): emu-test.sh saveprompt.
TARGET		:=	smw3ds-testsaveprompt
BUILD		:=	build-testsaveprompt
endif
ifneq ($(TEST_HANG),)
# An endless loop in game frame TEST_HANG, for the frame watchdog: emu-test.sh hang.
TARGET		:=	smw3ds-testhang
BUILD		:=	build-testhang
endif
ifeq ($(TEST_QUIT),1)
# L+R+X+Y closes the program as HOME > close does: emu-test.sh homeclose.
TARGET		:=	smw3ds-testquit
BUILD		:=	build-testquit
endif

# Game code and the shared SNES PPU/DSP. src/main.c, src/config.c and the OpenGL files
# are the SDL front end, which this directory replaces.
SOURCES		:=	. $(ROOT)/src $(ROOT)/src/snes $(ROOT)/smb1 $(ROOT)/smbll
SHADERDIR	:=	shaders
EXCLUDED	:=	main.c config.c opengl.c glsl_shader.c
INCLUDES	:=	include . $(ROOT)/src $(ROOT)

# Version from VERSION at the repo root (see tools/version.sh). TOPDIR is this directory
# in both make passes; ROOT is only right in the first. GIT_REV comes from
# tools/build-3ds.sh, since git can't see a worktree's repository from inside
# the container.
SMW3DS_VERSION	:=	$(strip $(shell cat $(TOPDIR)/$(ROOT)/VERSION 2>/dev/null))
ifeq ($(SMW3DS_VERSION),)
SMW3DS_VERSION	:=	?
endif
GIT_REV		?=	unknown

# Icon: APP_ICON (48x48) and APP_ICON_SMALL (24x24) PNGs, passed in by
# tools/build-3ds.sh: extracted from your ROM by tools/banner/, or the original art
# (tools/banner/original.py); devkitPro's default icon if make runs without them.
APP_ICON_SMALL	?=

# .cia: makerom and bannertool from tools/cia/fetch-tools.sh (mounted in the
# container by tools/build-3ds.sh), the banner image + sound from tools/banner/, settings
# in tools/cia/smw3ds.rsf. UniqueId is fixed so a new .cia replaces the installed one.
CIA_TOOLS	?=	/cia-tools
BANNER_PNG	?=
BANNER_WAV	?=
APP_UNIQUE_ID	:=	0xF53D0

# ROMFS=dir: that folder becomes the RomFS of the .3dsx and the .cia (romfs:/ in the
# game). tools/stage-sd.sh --with-rom puts the game data made from your ROM in it
# (dist/romfs/, tools/make-data.sh), so the game needs no files on the SD card. Such a
# build contains Nintendo's data: it is for your own use, never to be committed or shared.
# Without ROMFS the game reads the data from sdmc:/3ds/smw3ds/ (main_3ds.c).
ROMFS		?=
# Title version: makerom allows major/minor < 64 and micro < 16; a bigger patch number
# is capped at 15 (the full version is on the bottom screen anyway).
VERSION_WORDS	:=	$(subst ., ,$(SMW3DS_VERSION))
CIA_MAJOR	:=	$(word 1,$(VERSION_WORDS))
CIA_MINOR	:=	$(word 2,$(VERSION_WORDS))
CIA_MICRO	:=	$(shell p=$(word 3,$(VERSION_WORDS)); [ "$$p" -gt 15 ] 2>/dev/null && echo 15 || echo $$p)

# Shown by the Homebrew Launcher and the HOME Menu (SMDH short title, long title,
# publisher; the same text in every language). The version
# is on the bottom screen and in the .cia's title version, not in these.
APP_TITLE	:=	Super Mario World
APP_DESCRIPTION	:=	Super Mario World 3DS
APP_AUTHOR	:=	VibeMonkey & snesrev

#---------------------------------------------------------------------------------
# code generation
#---------------------------------------------------------------------------------
ARCH	:=	-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft

CFLAGS	:=	-g -Wall -O3 -mword-relocations -ffunction-sections -fdata-sections \
			-fno-strict-aliasing -std=gnu11 \
			-Wno-parentheses -Wno-unused-variable -Wno-unused-function \
			-Wno-unused-but-set-variable -Wno-missing-braces \
			$(ARCH)

CFLAGS	+=	$(INCLUDE) -D__3DS__ -DPPU_PIXEL_RGBA8 -DRTL_APU_QUEUE_LOCK -DPPU_FAST_RENDERER -DPPU_VRAM_DIRTY -DSMW_LOAD_MESSAGE_HOOK -DSMW_LAG_FRAMES_HOOK -DSMW_SPECIAL_WORLD_LOOK_OPTION -DSMW_LUIGI -DSMW_LM_NEWER -DSMW_LM_OLD -DRTL_SAVELOAD_STREAMS -DRTL_SAVE_DIR_HOOK -DSMW_CHEATS -DSMW_GLITCH_FIDELITY -DDSP_VOICE_GAIN \
			-DSMW_FIX_UPSTREAM_BUGS -DSMW_WIDESCREEN -DSMW_SPC_PLAYER_TOLERANT -DSMW_AMK -DSMW_UBERASM -DSMW_RANDOMIZER -DDSP_FAST -DPPU_MODE3 \
			-DSYSTEM_VOLUME_MIXER_AVAILABLE=0
# The DEBUG page's SPC700 / DSP time split (sampled; src/snes/apu.h), and copies of that
# code at -O2 and -Os for a hardware test ([Sound] ApuCode in smw.ini; apu_code_3ds.h)
CFLAGS	+=	-DAPU_PROFILE_HOOK -DAPU_CODE_VARIANTS
# Lunar Magic hack data is untrusted (any ROM the user picks): bounds checks in src/lm.c
CFLAGS	+=	-DSMW_LM_HARDENING
# `char` is signed, as on the PC (x86) where the game code was decompiled and is tested
# (compare mode, tools/hack-survey): ARM's default unsigned `char` turned a Hex-Rays
# `char i; ... i >= 0` loop in lm.c into an endless one (issue 20261205-133642).
CFLAGS	+=	-fsigned-char

# make PROFILE=1: per-stage PPU timings on the bottom screen (adds timer calls per line)
ifeq ($(PROFILE),1)
CFLAGS	+=	-DPPU_FAST_PROFILE
endif
ifeq ($(COMPARE),1)
CFLAGS	+=	-DGPU_PPU_COMPARE
endif
ifneq ($(COMPARE_EVERY),)
CFLAGS	+=	-DGPU_PPU_COMPARE_EVERY=$(COMPARE_EVERY)
endif
# COMPARE_IN_AIR=1: compare every frame while the player is in the air (see main_3ds.c)
ifeq ($(COMPARE_IN_AIR),1)
CFLAGS	+=	-DGPU_PPU_COMPARE_IN_AIR
endif
ifneq ($(COMPARE_FROM),)
CFLAGS	+=	-DGPU_PPU_COMPARE_FROM=$(COMPARE_FROM) -DGPU_PPU_COMPARE_TO=$(COMPARE_TO)
endif
ifneq ($(TEST_LEVEL),)
CFLAGS	+=	-DSMW3DS_TEST_LEVEL=$(TEST_LEVEL)
endif
# TEST_POWERUP=2: Mario always has that power-up inside levels (2 = cape; see test_level.h)
ifneq ($(TEST_POWERUP),)
CFLAGS	+=	-DSMW3DS_TEST_POWERUP=$(TEST_POWERUP)
endif
# TEST_MIDWAY=1: levels start at their midway point, Mario with star power (test_level.h)
ifeq ($(TEST_MIDWAY),1)
CFLAGS	+=	-DSMW3DS_TEST_MIDWAY
endif
# TEST_RIDE=N: inside levels Mario moves N pixels right per frame in the air (test_level.h)
ifneq ($(TEST_RIDE),)
CFLAGS	+=	-DSMW3DS_TEST_RIDE=$(TEST_RIDE)
endif
# TEST_FLY=1: the first level after the overworld plays a scripted cape flight (test_level.h)
ifeq ($(TEST_FLY),1)
CFLAGS	+=	-DSMW3DS_TEST_FLY
endif
ifneq ($(TEST_EXIT),)
CFLAGS	+=	-DSMW3DS_TEST_EXIT=$(TEST_EXIT) $(CFLAGS_TEST_CUTSCENE)
endif
# TEST_SUBMAP=1: switch from Yoshi's Island to the main map on the first overworld (test_level.h)
ifeq ($(TEST_SUBMAP),1)
CFLAGS	+=	-DSMW3DS_TEST_SUBMAP
endif
# TEST_STEREO=1: 3D as with the slider up; test_stereo.txt picks the eye shown (stereo_3ds.h)
ifeq ($(TEST_STEREO),1)
CFLAGS	+=	-DSMW3DS_TEST_STEREO
endif
# TEST_OW=0x15: start on the main-map overworld at that translevel (see test_level.h)
ifneq ($(TEST_OW),)
CFLAGS	+=	-DSMW3DS_TEST_OW=$(TEST_OW)
endif
# TEST_HANG=N: an endless loop in game frame N, for the frame watchdog (watchdog_3ds.c)
ifneq ($(TEST_HANG),)
CFLAGS	+=	-DSMW3DS_TEST_HANG=$(TEST_HANG)
endif
# TEST_QUIT=1: L+R+X+Y closes the program as HOME > close would (test_quit_3ds.c)
ifeq ($(TEST_QUIT),1)
CFLAGS	+=	-DSMW3DS_TEST_QUIT
LDFLAGS_TEST	:=	-Wl,--wrap=aptMainLoop,--wrap=aptShouldClose,--wrap=C3D_FrameBegin,--wrap=gspWaitForEvent
endif

ASFLAGS	:=	-g $(ARCH)
LDFLAGS	=	-specs=3dsx.specs -g $(ARCH) -Wl,--gc-sections -Wl,-Map,$(notdir $*.map) $(LDFLAGS_TEST)

LIBS	:=	-lcitro3d -lctru -lm
LIBDIRS	:=	$(CTRULIB) $(PORTLIBS)

#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export TOPDIR	:=	$(CURDIR)

# Search only for .c files in the source dirs (not VPATH), so object files left over
# from a PC build in src/ are never mistaken for 3DS objects.
export SRCDIRS	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) $(CURDIR)/$(SHADERDIR)
export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(filter-out $(EXCLUDED),$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c))))

export LD	:=	$(CC)

PICAFILES	:=	$(notdir $(wildcard $(SHADERDIR)/*.v.pica))
export OFILES	:=	$(PICAFILES:.v.pica=.shbin.o) $(CFILES:.c=.o)
export HFILES	:=	$(PICAFILES:.v.pica=_shbin.h)

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

ifeq ($(strip $(NO_SMDH)),)
	export _3DSXFLAGS += --smdh=$(CURDIR)/$(TARGET).smdh
endif
export ROMFS_DIR	:=	$(if $(strip $(ROMFS)),$(abspath $(ROMFS)))
ifneq ($(ROMFS_DIR),)
	export _3DSXFLAGS += --romfs=$(ROMFS_DIR)
endif

.PHONY: all clean cia

all: $(BUILD)
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

cia: all
	@[ -n "$(BANNER_PNG)" ] && [ -n "$(BANNER_WAV)" ] || { echo "cia: set BANNER_PNG and BANNER_WAV" >&2; exit 1; }
	@$(CIA_TOOLS)/bannertool makebanner -i "$(BANNER_PNG)" -a "$(BANNER_WAV)" -o $(BUILD)/banner.bnr > /dev/null
	@# The settings plus, with ROMFS, the RomFS section that puts the folder inside.
	@cp $(ROOT)/tools/cia/smw3ds.rsf $(BUILD)/$(TARGET).rsf
	@if [ -n "$(ROMFS_DIR)" ]; then printf 'RomFs:\n  RootPath: %s\n' "$(ROMFS_DIR)" >> $(BUILD)/$(TARGET).rsf; fi
	@# The program (.cxi) first, then the .cia around it: tools/emu-test.sh runs that same
	@# .cxi (CIA=1), since the emulator core can't install a .cia.
	@$(CIA_TOOLS)/makerom -f cxi -o $(BUILD)/$(TARGET).cxi -target t -exefslogo \
		-elf $(TARGET).elf -rsf $(BUILD)/$(TARGET).rsf \
		-icon $(TARGET).smdh -banner $(BUILD)/banner.bnr \
		-DAPP_UNIQUE_ID=$(APP_UNIQUE_ID)
	@$(CIA_TOOLS)/makerom -f cia -o $(TARGET).cia -target t -content $(BUILD)/$(TARGET).cxi:0:0 \
		-major $(CIA_MAJOR) -minor $(CIA_MINOR) -micro $(CIA_MICRO)
	@echo built ... $(TARGET).cia

$(BUILD):
	@mkdir -p $@

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).3dsx $(TARGET).cia $(OUTPUT).smdh $(TARGET).elf $(TARGET).map

#---------------------------------------------------------------------------------
else
#---------------------------------------------------------------------------------

vpath %.c $(SRCDIRS)
vpath %.v.pica $(SRCDIRS)

DEPENDS	:=	$(OFILES:.o=.d)

ifeq ($(strip $(NO_SMDH)),)
$(OUTPUT).3dsx	:	$(OUTPUT).elf $(OUTPUT).smdh
else
$(OUTPUT).3dsx	:	$(OUTPUT).elf
endif

$(OUTPUT).elf	:	$(OFILES)

# The .3dsx again when ROMFS or a file in it changes (or a build is made without it).
ROMFS_STAMP := $(DEPSDIR)/romfs.$(shell { echo '$(ROMFS_DIR)'; [ -z '$(ROMFS_DIR)' ] || find '$(ROMFS_DIR)' -type f -printf '%P %s %T@\n' | sort; } | md5sum | cut -c1-12)
$(OUTPUT).3dsx : $(ROMFS_STAMP)
$(ROMFS_STAMP):
	@rm -f $(DEPSDIR)/romfs.*
	@touch $@

# C files may include the generated shader headers.
$(filter-out %.shbin.o,$(OFILES)) : $(HFILES)

# Rebuild everything when the compiler flags change (e.g. COMPARE_FROM=... options):
# make doesn't notice that by itself.
CFLAGS_STAMP := $(DEPSDIR)/cflags.$(shell echo '$(CFLAGS)' | md5sum | cut -c1-12)
$(filter-out %.shbin.o,$(OFILES)) : $(CFLAGS_STAMP)
$(CFLAGS_STAMP):
	@rm -f $(DEPSDIR)/cflags.*
	@touch $@

# The SPC700 + DSP code's smaller copies (apu_code_3ds.h).
apu_code_o2.o : CFLAGS += -O2
apu_code_os.o : CFLAGS += -Os
# AddmusicK's engine in C (smw_amk_driver.c): its ~8 ticks per audio block run between the
# DSP's 534 steps, so code size (instruction cache misses) matters more than speed: at
# -Os 24-27 KB of ARM code per version family, at -O3 39-42 KB.
smw_amk_drv_108.o smw_amk_drv_109.o : CFLAGS += -Os

# The version and git revision reach only version.o, so a new commit or
# version doesn't rebuild the whole game.
version.o : CFLAGS += -DSMW3DS_VERSION='"$(SMW3DS_VERSION)"' -DSMW3DS_GIT_REV='"$(GIT_REV)"'
VERSION_STAMP := $(DEPSDIR)/version.$(shell echo '$(SMW3DS_VERSION) $(GIT_REV)' | md5sum | cut -c1-12)
version.o : $(VERSION_STAMP)
# Like 3ds_rules' %.smdh, plus the small icon (smdhtool scales the big one without it).
$(OUTPUT).smdh : $(APP_ICON) $(APP_ICON_SMALL) $(MAKEFILE_LIST)
	@smdhtool --create "$(APP_TITLE)" "$(APP_DESCRIPTION)" "$(APP_AUTHOR)" $(APP_ICON) $@ $(APP_ICON_SMALL)
	@echo built ... $(notdir $@)
$(VERSION_STAMP):
	@rm -f $(DEPSDIR)/version.*
	@touch $@

.PRECIOUS	:	%.shbin
%.shbin.o %_shbin.h : %.shbin
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------
