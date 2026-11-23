CROSS ?= /opt/amiga/bin/m68k-amigaos-
DEBUG ?= 0
FASTWAIT ?= 0
# PROBES=1 compiles the boot-time engine experiments (MMIO/VRAM sampling,
# CP no-op batches, CP function matrix, indirect-buffer matrix, fallback
# probe) into DEBUG chip builds. Default 0: the debug chip then boots with
# only the passive debug port and counters active.
PROBES ?= 0
# PPCRING=0 builds a fallback-only driver: no interface-20 PPC engine
# lease, the RADEON3D_CAP_PPC_RING bit is never advertised and every lease
# is refused. Default 1 (PPC-direct 3D preferred, 68k paths stay available
# as the automatic fallback).
PPCRING ?= 1
CC := $(CROSS)gcc
STRIP := $(CROSS)strip

ifeq ($(FASTWAIT),1)
ifeq ($(DEBUG),1)
TARGET ?= Radeon9200-debug-fastwait.chip
CARD_TARGET ?= Prometheus-debug.card
BUILD_DIR ?= build-debug-fastwait
else
TARGET ?= Radeon9200-fastwait.chip
CARD_TARGET ?= Prometheus.card
BUILD_DIR ?= build-fastwait
endif
else ifeq ($(DEBUG),1)
TARGET ?= Radeon9200-debug.chip
CARD_TARGET ?= Prometheus-debug.card
BUILD_DIR ?= build-debug
else
TARGET ?= Radeon9200.chip
CARD_TARGET ?= Prometheus.card
BUILD_DIR ?= build
endif
ifeq ($(PPCRING),0)
TARGET := Radeon9200-noppcring.chip
CARD_TARGET := Prometheus.card
BUILD_DIR := build-noppcring
endif
# CPUCODE=<file> builds Radeon9200-cpucode.chip with the CP microcode read
# from <file> (256 pairs of big-endian longs, DATAL first: the layout of
# src/r200_microcode.c) instead of the built-in R200 table. For experiments
# with other vendors' microcode, which stays a local file and never enters
# this repository: the generated C file lives in the build directory only.
CPUCODE ?=
ifneq ($(CPUCODE),)
TARGET := Radeon9200-cpucode.chip
BUILD_DIR := build-cpucode
endif
CARD_BUILD_DIR := $(BUILD_DIR)/prometheus-card
P96_SCREEN_TEST := $(BUILD_DIR)/p96screen
P96_OVERLAP_TEST := $(BUILD_DIR)/p96overlap
P96_WINDOWMOVE_TEST := $(BUILD_DIR)/p96windowmove
RTG_PRESENT_TEST := $(BUILD_DIR)/rtgpresent
P2C_TEST := $(BUILD_DIR)/p2ctest
MICROCODE_TOOL := $(BUILD_DIR)/RadeonMicrocode

P96_DIR := Picasso96Develop
BYTESWAP_DIR := OpenPci2.1-SDK290208/Include

SOURCES := \
	src/startup.c \
	src/library.c \
	src/radeon9200.c \
	src/dma.c \
	src/r200_microcode.c \
	src/radeon_cp.c \
	src/radeon3d_service.c \
	src/radeon_debug.c \
	src/radeon_cursor.c \
	src/radeon_accel.c \
	src/radeon_bios.c \
	src/radeon_mode.c \
	src/runtime_shim.c
OBJECTS := $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(SOURCES))
ifneq ($(CPUCODE),)
OBJECTS := $(filter-out $(BUILD_DIR)/r200_microcode.o,$(OBJECTS)) $(BUILD_DIR)/gen/r200_microcode_ext.o
endif

CARD_DIR := Prometheus/PrometheusCard
CARD_SOURCES := \
	$(CARD_DIR)/vbcc_libinit.c \
	$(CARD_DIR)/dma.c \
	$(CARD_DIR)/card_radeon9200.c \
	$(CARD_DIR)/card_s3virge.c \
	$(CARD_DIR)/card_3dlabspermedia2.c \
	$(CARD_DIR)/card_3dfxvoodoo.c \
	$(CARD_DIR)/card.c
CARD_OBJECTS := $(patsubst $(CARD_DIR)/%.c,$(CARD_BUILD_DIR)/%.o,$(CARD_SOURCES))

CPPFLAGS := \
	-Iinclude \
	-IPrometheus/PromLib \
	-I$(P96_DIR)/PrivateInclude \
	-I$(BYTESWAP_DIR)

ifeq ($(DEBUG),1)
CPPFLAGS += -DDEBUG
endif
ifeq ($(PROBES),1)
CPPFLAGS += -DRADEON_BOOT_PROBES=1
endif
ifeq ($(FASTWAIT),1)
CPPFLAGS += -DRADEON_FAST_WAIT
endif
ifeq ($(PPCRING),0)
CPPFLAGS += -DRADEON_DISABLE_PPC_RING=1
endif
# An external microcode is only loaded for its MPEG-2 (PACKET3 0x31) handler:
# advertise RADEON3D_CAP_MPEG2_IDCT so clients may use it. CPUCODE_IDCT=0
# builds one without the bit (a microcode not known to unlock the iDCT).
CPUCODE_IDCT ?= 1
ifneq ($(CPUCODE),)
ifeq ($(CPUCODE_IDCT),1)
override CPPFLAGS += -DRADEON_CPUCODE_IDCT=1
endif
endif

CFLAGS := \
	-std=gnu99 \
	-O2 \
	-Wall \
	-Wextra \
	-Werror \
	-Wmissing-prototypes \
	-Wstrict-prototypes \
	-m68020-60 \
	-mregparm=4 \
	-msmall-code \
	-noixemul \
	-ffreestanding \
	-fno-builtin

LDFLAGS := \
	-m68020-60 \
	-mregparm=4 \
	-msmall-code \
	-noixemul \
	-ramiga-lib \
	-nostartfiles \
	-nodefaultlibs

LDLIBS := -lamiga -lgcc

CARD_CPPFLAGS := \
	-I$(CARD_DIR) \
	-IPrometheus/PromLib \
	-IPrometheus/PromLib/include \
	-I$(CARD_DIR)/proto \
	-I$(CARD_DIR)/clib \
	-I$(CARD_DIR)/inline
ifeq ($(DEBUG),1)
CARD_CPPFLAGS += -DRADEON3D_DEBUG_CHIP
endif
CARD_CFLAGS := \
	-std=gnu99 \
	-O2 \
	-Wall \
	-m68020-60 \
	-mregparm=4 \
	-noixemul \
	-ffreestanding \
	-fno-builtin
CARD_LDFLAGS := \
	-m68020-60 \
	-mregparm=4 \
	-noixemul \
	-ramiga-lib \
	-nostartfiles \
	-nodefaultlibs

ifeq ($(DEBUG),1)
LDLIBS := -ldebug -lc $(LDLIBS)
endif

VBCC_ROOT ?= /home/mirek/vbcc
VBCC_NDK ?= /opt/amiga/m68k-amigaos/ndk-include
VBCC_INCLUDE := $(VBCC_ROOT)/build/targets/m68k-amigaos/include
ABI_CHECK_GCC := $(BUILD_DIR)/abi/radeon3d-gcc.o
ABI_CHECK_VBCC := $(BUILD_DIR)/abi/radeon3d-vbcc.o
R3D_INFO_TEST := $(BUILD_DIR)/radeon3dinfo
R3D_SESSIONS_TEST := $(BUILD_DIR)/radeon3dsessions
R3D_PHASE1_TEST := $(BUILD_DIR)/radeon3dphase1
R3D_REPLAY_TEST := $(BUILD_DIR)/r3dreplay
R3D_IB_TEST := $(BUILD_DIR)/r3dib
VRAM_STREAM_TEST := $(BUILD_DIR)/vramstream

# Phase-0 PPC reachability probe (docs/09-ppc-direct-ring-design.md):
# a 68k companion plus a WarpOS PPC client. The PPC half needs the local
# vbcc +warpos target; see the targets below for the exact environment.
PHASE0_DIR := tools/phase0
PHASE0_HOST := $(BUILD_DIR)/phase0host
PHASE0_PPC_DIR := build/phase0
PHASE0_PPC := $(PHASE0_PPC_DIR)/ppcphase0
PHASE0_PPC_ASM := $(PHASE0_PPC_DIR)/phase0ppc_asm.o
PHASE2_DIR := tools/phase2
PHASE2_HOST := $(BUILD_DIR)/phase2host
PHASE2_PPC := $(PHASE0_PPC_DIR)/ppcphase2
VBCC_ROOT ?= /home/mirek/vbcc
VBCC_NDK ?= /opt/amiga/m68k-amigaos/ndk-include
PPC_INCLUDE := $(VBCC_ROOT)/build/targets/ppc-warpos/include

.PHONY: all abi-check clean r3d-tools tools vramstream r3dreplay r3dib phase0 phase2

all: $(TARGET) $(CARD_TARGET)

tools: $(P96_SCREEN_TEST) $(P96_OVERLAP_TEST) $(P96_WINDOWMOVE_TEST) \
	$(RTG_PRESENT_TEST) $(P2C_TEST) $(MICROCODE_TOOL)

vramstream: $(VRAM_STREAM_TEST)

r3dreplay: $(R3D_REPLAY_TEST)

r3dib: $(R3D_IB_TEST)

phase0: $(PHASE0_HOST) $(PHASE0_PPC)

phase2: $(PHASE2_HOST) $(PHASE2_PPC)

$(PHASE2_HOST): $(PHASE2_DIR)/phase2host.c $(PHASE2_DIR)/phase2_regs.h \
		$(PHASE0_DIR)/phase0_regs.h include/radeon3d.h \
		include/clib/radeon3d_protos.h include/inline/radeon3d.h
	mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -Wextra -Werror -Wmissing-prototypes \
		-Wstrict-prototypes -m68020-60 -noixemul -Iinclude \
		-I$(PHASE2_DIR) $< -lamiga -o $@

$(PHASE2_PPC): $(PHASE2_DIR)/ppcphase2.c $(PHASE2_DIR)/phase2_regs.h \
		$(PHASE0_DIR)/phase0_regs.h $(PHASE0_PPC_ASM) \
		| $(PHASE0_PPC_DIR)
	VBCC=$(VBCC_ROOT)/build PATH="$(VBCC_ROOT)/build/bin:$$PATH" \
		$(VBCC_ROOT)/build/bin/vc +warpos -c99 -O2 -amiga-align \
		-I$(PHASE2_DIR) -I$(PHASE0_DIR) -I$(PPC_INCLUDE) \
		-I$(VBCC_NDK) $< $(PHASE0_PPC_ASM) -lamiga -o $@

$(PHASE0_HOST): $(PHASE0_DIR)/phase0_control.c $(PHASE0_DIR)/phase0_regs.h \
		include/radeon3d.h include/clib/radeon3d_protos.h \
		include/inline/radeon3d.h
	mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -Wextra -Werror -Wmissing-prototypes \
		-Wstrict-prototypes -m68020-60 -noixemul -Iinclude \
		-I$(PHASE0_DIR) -IPrometheus/PromLib \
		-IPrometheus/PrometheusCard $< -lamiga -o $@

$(PHASE0_PPC_DIR):
	mkdir -p $(PHASE0_PPC_DIR)

$(PHASE0_PPC_ASM): $(PHASE0_DIR)/phase0ppc.s | $(PHASE0_PPC_DIR)
	VBCC=$(VBCC_ROOT)/build PATH="$(VBCC_ROOT)/build/bin:$$PATH" \
		$(VBCC_ROOT)/build/bin/vasmppc_std -quiet -big -m7410 \
		-Fhunk -sdreg=2 -opt-branch $< -o $@

$(PHASE0_PPC): $(PHASE0_DIR)/ppcphase0.c $(PHASE0_DIR)/phase0_regs.h \
		$(PHASE0_PPC_ASM)
	VBCC=$(VBCC_ROOT)/build PATH="$(VBCC_ROOT)/build/bin:$$PATH" \
		$(VBCC_ROOT)/build/bin/vc +warpos -c99 -O2 -amiga-align \
		-I$(PHASE0_DIR) -I$(PPC_INCLUDE) -I$(VBCC_NDK) $< \
		$(PHASE0_PPC_ASM) -lamiga -o $@

$(R3D_IB_TEST): tools/r3dib.c include/radeon3d.h \
		include/proto/radeon3d.h include/clib/radeon3d_protos.h \
		include/inline/radeon3d.h
	mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -Wextra -Werror -Wmissing-prototypes \
		-Wstrict-prototypes -m68020-60 -noixemul -Iinclude $< -lamiga -o $@

$(R3D_REPLAY_TEST): tools/r3dreplay.c include/radeon3d.h \
		include/proto/radeon3d.h include/clib/radeon3d_protos.h \
		include/inline/radeon3d_protos.h
	mkdir -p $(dir $@)
	VBCC=$(VBCC_ROOT)/build PATH="$(VBCC_ROOT)/build/bin:$$PATH" \
		vc +aos68k -c99 -O=1 -Iinclude -Itools \
		-I$(P96_DIR)/PrivateInclude \
		-I$(VBCC_INCLUDE) -I$(VBCC_NDK) $< -lmieees -o $@


$(VRAM_STREAM_TEST): tools/vramstream.c
	mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -Wextra -Werror -m68020-60 -noixemul \
		-Iinclude $< -lamiga -o $@

abi-check: $(ABI_CHECK_GCC) $(ABI_CHECK_VBCC)

r3d-tools: $(R3D_INFO_TEST) $(R3D_SESSIONS_TEST) $(R3D_PHASE1_TEST)

$(ABI_CHECK_GCC): tools/radeon3d_abi_check.c include/radeon3d.h \
		include/proto/radeon3d.h include/clib/radeon3d_protos.h \
		include/inline/radeon3d.h
	mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -Wextra -Werror -m68020-60 -mregparm=4 \
		-noixemul -Iinclude -I$(P96_DIR)/PrivateInclude -c $< -o $@

$(ABI_CHECK_VBCC): tools/radeon3d_abi_check.c include/radeon3d.h \
		include/proto/radeon3d.h include/clib/radeon3d_protos.h \
		include/inline/radeon3d_protos.h
	mkdir -p $(dir $@)
	VBCC=$(VBCC_ROOT)/build PATH="$(VBCC_ROOT)/build/bin:$$PATH" \
		vc +aos68k -c99 -O=1 -Iinclude -I$(P96_DIR)/PrivateInclude \
		-I$(VBCC_INCLUDE) -I$(VBCC_NDK) -c $< -o $@

$(R3D_INFO_TEST): tools/radeon3dinfo.c include/radeon3d.h \
		include/proto/radeon3d.h include/clib/radeon3d_protos.h \
		include/inline/radeon3d_protos.h
	mkdir -p $(dir $@)
	VBCC=$(VBCC_ROOT)/build PATH="$(VBCC_ROOT)/build/bin:$$PATH" \
		vc +aos68k -c99 -O=1 -Iinclude -I$(P96_DIR)/PrivateInclude \
		-I$(VBCC_INCLUDE) -I$(VBCC_NDK) $< -o $@

$(R3D_SESSIONS_TEST): tools/radeon3dsessions.c include/radeon3d.h \
		include/proto/radeon3d.h include/clib/radeon3d_protos.h \
		include/inline/radeon3d_protos.h
	mkdir -p $(dir $@)
	VBCC=$(VBCC_ROOT)/build PATH="$(VBCC_ROOT)/build/bin:$$PATH" \
		vc +aos68k -c99 -O=1 -Iinclude -I$(P96_DIR)/PrivateInclude \
		-I$(VBCC_INCLUDE) -I$(VBCC_NDK) $< -o $@

$(R3D_PHASE1_TEST): tools/radeon3dphase1.c include/radeon3d.h \
		include/proto/radeon3d.h include/clib/radeon3d_protos.h \
		include/inline/radeon3d_protos.h
	mkdir -p $(dir $@)
	VBCC=$(VBCC_ROOT)/build PATH="$(VBCC_ROOT)/build/bin:$$PATH" \
		vc +aos68k -c99 -O=1 -Iinclude -I$(P96_DIR)/PrivateInclude \
		-I$(VBCC_INCLUDE) -I$(VBCC_NDK) $< -o $@

$(P96_SCREEN_TEST): tools/p96screen.c
	mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -Wextra -Werror -m68020-60 -noixemul \
		-Iinclude $< -lamiga -o $@

$(P96_OVERLAP_TEST): tools/p96overlap.c
	mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -Wextra -Werror -m68020-60 -noixemul \
		-Iinclude $< -lamiga -o $@

$(P96_WINDOWMOVE_TEST): tools/p96windowmove.c
	mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -Wextra -Werror -m68020-60 -noixemul \
		-Iinclude $< -lamiga -o $@

$(RTG_PRESENT_TEST): tools/rtgpresent.c
	mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -Wextra -Werror -m68020-60 -noixemul \
		-Iinclude $< -lamiga -o $@

# extracts the MPEG-2 CP microcode from the user's own Mac OS X driver
# (docs/05 section 4.3); plain C, no Amiga headers
$(MICROCODE_TOOL): tools/RadeonMicrocode.c
	@mkdir -p $(dir $@)
	$(CROSS)gcc -O2 -noixemul -Wall -Werror -o $@ $<

$(P2C_TEST): tools/p2ctest.c
	mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -Wextra -Werror -m68020-60 -noixemul \
		-Iinclude $< -lamiga -o $@

$(TARGET): $(OBJECTS)
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $(BUILD_DIR)/$@
	$(STRIP) --strip-unneeded $(BUILD_DIR)/$@ -o $@

$(CARD_TARGET): $(CARD_OBJECTS)
	$(CC) $(CARD_LDFLAGS) $^ -lamiga -lgcc -o $(CARD_BUILD_DIR)/$@
	$(STRIP) --strip-unneeded $(CARD_BUILD_DIR)/$@ -o $@

$(BUILD_DIR)/%.o: src/%.c
	mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/gen/r200_microcode_ext.c: $(CPUCODE)
	mkdir -p $(dir $@)
	python3 -c 'import sys,struct; d=open(sys.argv[1],"rb").read(); \
assert len(d) >= 2048, "microcode file shorter than 2048 bytes"; \
p=[struct.unpack(">II", d[8*i:8*i+8]) for i in range(256)]; \
print("/* generated from %s by the Makefile (CPUCODE): local only */" % sys.argv[1]); \
print("#include \"r200_microcode.h\""); \
print("const ULONG RadeonR200CpMicrocode[256][2] = {"); \
[print("    { 0x%08x, 0x%08x }," % x) for x in p]; print("};")' $(CPUCODE) > $@

$(BUILD_DIR)/gen/r200_microcode_ext.o: $(BUILD_DIR)/gen/r200_microcode_ext.c
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) -c $< -o $@

$(CARD_BUILD_DIR)/%.o: $(CARD_DIR)/%.c
	mkdir -p $(dir $@)
	$(CC) $(CARD_CPPFLAGS) $(CARD_CFLAGS) -MMD -MP -c $< -o $@

-include $(OBJECTS:.o=.d) $(CARD_OBJECTS:.o=.d)

clean:
	rm -rf build build-debug build-fastwait build-debug-fastwait \
		build-noppcring \
		Radeon9200.chip Radeon9200-debug.chip \
		Radeon9200-fastwait.chip Radeon9200-debug-fastwait.chip \
		Radeon9200-noppcring.chip \
		Radeon9200.card Radeon9200-debug.card \
		Prometheus.card Prometheus-debug.card
