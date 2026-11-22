# Evergreen.chip (Radeon HD 5450 / Cedar), Prometheus.card and
# prometheus.library (from the Prometheus submodule, branch evergreen), the
# hardware bring-up tools, and the host-side tests.
#
#   make            chip + card + tools
#   make test       host build of the hardware core and its unit tests
#   make dist       collect everything for PI0:evg/ under build/dist
#   make deploy     dist, then copy it to the Pi share (tools/amiga.py)

CROSS ?= $(HOME)/amiga/toolchains/images/m68k/opt/m68k-amigaos/bin/m68k-amigaos-
CC := $(CROSS)gcc
STRIP := $(CROSS)strip
HOSTCC ?= gcc
PYTHON ?= python3
DEBUG ?= 0

ifeq ($(DEBUG),1)
BUILD := build-debug
else
BUILD := build
endif
CHIP_NAME := Evergreen.chip
CHIP_TARGET := $(BUILD)/$(CHIP_NAME)
CARD_TARGET := $(BUILD)/Prometheus.card

P96_INC := Picasso96Develop/PrivateInclude
CARD_DIR := Prometheus/PrometheusCard

# Hardware core: OS-free C shared by the chip, the CLI tools and the host
# tests. eg_cfg_prm.c is the prometheus.library binding (Amiga only).
HW_SOURCES := \
	src/hw/eg_hw.c \
	src/hw/eg_pci.c \
	src/hw/eg_rom.c \
	src/hw/eg_atom.c \
	src/hw/atom/atom.c \
	src/hw/eg_post.c \
	src/hw/eg_mode.c \
	src/hw/eg_i2c.c \
	src/hw/eg_cp.c \
	src/hw/eg_ucode.c \
	src/hw/eg_shaders.c \
	src/hw/eg_draw.c \
	src/hw/xati/evergreen_accel.c \
	src/hw/xati/evergreen_shader.c \
	src/hw/eg_cursor.c
# (files not written yet are skipped while the phases progress)
HW_SOURCES := $(filter $(wildcard src/hw/*.c src/hw/atom/*.c src/hw/xati/*.c) src/hw/eg_ucode.c,$(HW_SOURCES))
HW_AMIGA_SOURCES := $(HW_SOURCES) src/hw/eg_cfg_prm.c

# startup.c and library.c must stay first: the ROMTag has to live in the
# first code hunk of the chip.
CHIP_SOURCES := \
	src/chip/startup.c \
	src/chip/library.c \
	src/chip/egchip.c \
	src/chip/p96_mode.c \
	src/chip/p96_accel.c \
	src/chip/p96_cursor.c \
	src/chip/eg3d.c \
	src/chip/debug.c \
	src/chip/runtime_shim.c

TOOLS := $(filter $(patsubst tools/%.c,%,$(wildcard tools/eg*.c)),egprobe egdma egrom egpost egmode egcp eg2d eg3ddemo egstate)
P96_TOOLS := p96screen rtgpresent wbmode p2ctest
P96_TOOL_BINARIES := $(addprefix $(BUILD)/tools/,$(P96_TOOLS))
ICON_TOOLTYPES := BOARDTYPE=Prometheus
TOOL_COMMON := tools/tool_env.c tools/eg_setup.c

CARD_SOURCES := \
	$(CARD_DIR)/vbcc_libinit.c \
	$(CARD_DIR)/dma.c \
	$(CARD_DIR)/card_radeon9200.c \
	$(CARD_DIR)/card_geforce7200.c \
	$(CARD_DIR)/card_evergreen.c \
	$(CARD_DIR)/card_s3virge.c \
	$(CARD_DIR)/card_3dlabspermedia2.c \
	$(CARD_DIR)/card_3dfxvoodoo.c \
	$(CARD_DIR)/card.c

WARN := -Wall -Wextra -Werror -Wmissing-prototypes -Wstrict-prototypes
# the ported interpreter keeps its upstream style
ATOM_WARN := -Wall -Wno-unused-parameter -Wno-sign-compare -Wno-unused-variable \
	-Wno-unused-but-set-variable -Wno-missing-field-initializers
PROM_INC := -IPrometheus/PromLib -I$(CARD_DIR)

CHIP_CPPFLAGS := -Isrc/hw -Isrc/hw/atom -Isrc/hw/xati -Isrc/chip -Iinclude -I$(P96_INC) $(PROM_INC)
CHIP_CFLAGS := -std=gnu99 -O2 -m68020-60 -mregparm=4 -msmall-code \
	-noixemul -ffreestanding -fno-builtin
CHIP_LDFLAGS := -m68020-60 -mregparm=4 -msmall-code -noixemul -ramiga-lib \
	-nostartfiles -nodefaultlibs
CHIP_LDLIBS := -lamiga -lgcc

TOOL_CPPFLAGS := -Isrc/hw -Isrc/hw/atom -Isrc/hw/xati -Itools -Iinclude -I$(P96_INC) $(PROM_INC)
TOOL_CFLAGS := -std=gnu99 -O2 -m68020-60 -noixemul
TOOL_LDLIBS := -lamiga

CARD_CPPFLAGS := -I$(CARD_DIR) -IPrometheus/PromLib \
	-IPrometheus/PromLib/include -I$(CARD_DIR)/proto -I$(CARD_DIR)/clib \
	-I$(CARD_DIR)/inline
CARD_CFLAGS := -std=gnu99 -O2 -Wall -m68020-60 -mregparm=4 -noixemul \
	-ffreestanding -fno-builtin
CARD_LDFLAGS := -m68020-60 -mregparm=4 -noixemul -ramiga-lib -nostartfiles \
	-nodefaultlibs

HOST_CFLAGS := -std=gnu99 -O1 -g -DEG_HOST \
	-fsanitize=address,undefined -fno-omit-frame-pointer
HOST_CPPFLAGS := -Isrc/hw -Isrc/hw/atom -Isrc/hw/xati -Ihost

ifeq ($(DEBUG),1)
CHIP_CPPFLAGS += -DDEBUG
endif

warn = $(if $(findstring /atom/,$1)$(findstring /xati/,$1),$(ATOM_WARN),$(WARN))

CHIP_OBJECTS := $(patsubst src/%.c,$(BUILD)/chip/%.o,$(CHIP_SOURCES) \
	$(HW_AMIGA_SOURCES))
TOOL_HW_OBJECTS := $(patsubst src/%.c,$(BUILD)/tools/%.o,$(HW_AMIGA_SOURCES))
TOOL_COMMON_OBJECTS := $(patsubst tools/%.c,$(BUILD)/tools/%.o,$(TOOL_COMMON))
TOOL_BINARIES := $(addprefix $(BUILD)/tools/,$(TOOLS))
CARD_OBJECTS := $(patsubst $(CARD_DIR)/%.c,$(BUILD)/card/%.o,$(CARD_SOURCES))
HOST_SOURCES := $(HW_SOURCES) host/mock.c host/test_main.c
HOST_TEST := $(BUILD)/host/egtest

.PHONY: promlib package all chip card tools test dist deploy clean
.SECONDARY:

all: chip card tools

chip: $(CHIP_TARGET)
card: $(CARD_TARGET)
tools: $(TOOL_BINARIES) $(P96_TOOL_BINARIES)

# generated data: microcode (big-endian words, from linux-firmware) and
# shader blobs (little-endian GPU words, built on the host)
# AMD's licence allows binary redistribution only: the C table is generated
# here from linux-firmware and never committed (.gitignore).
FIRMWARE ?= /lib/firmware/radeon
src/hw/eg_ucode.c: tools/mkucode.py
	@test -f $(FIRMWARE)/CEDAR_pfp.bin -o -f $(FIRMWARE)/CEDAR_pfp.bin.zst || \
		{ echo "CEDAR microcode not found in $(FIRMWARE) (linux-firmware radeon/)"; exit 1; }
	@mkdir -p build/firmware
	for f in CEDAR_pfp CEDAR_me; do \
		if [ -f $(FIRMWARE)/$$f.bin ]; then cp $(FIRMWARE)/$$f.bin build/firmware/; \
		else zstd -qdcf $(FIRMWARE)/$$f.bin.zst > build/firmware/$$f.bin; fi; done
	$(PYTHON) tools/mkucode.py build/firmware $@

$(BUILD)/tools/egdma: tools/egdma.c
	@mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -m68020-60 -noixemul $(PROM_INC) $< -lamiga -o $@

$(BUILD)/tools/egprobe: tools/egprobe.c
	@mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -m68020-60 -noixemul $(PROM_INC) $< -lamiga -o $@

$(BUILD)/tools/p96screen: tools/p96screen.c include/libraries/Picasso96.h
	@mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -Wextra -Werror -m68020-60 -noixemul \
		-Iinclude $< -lamiga -o $@

# from Radeon9200 (r200-p96-driver): planar-to-chunky check, driver-neutral
$(BUILD)/tools/p2ctest: tools/p2ctest.c
	@mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -m68020-60 -noixemul -Iinclude $< -lamiga -o $@

$(BUILD)/tools/rtgpresent: tools/rtgpresent.c
	@mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -Wextra -Werror -m68020-60 -noixemul \
		-Iinclude $< -lamiga -o $@

$(BUILD)/tools/wbmode: tools/wbmode.c
	@mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O2 -Wall -Wextra -Werror -m68020-60 -noixemul \
		-Iinclude $< -lamiga -o $@

# prometheus.library 4.7 (Prometheus/PromLib): GCC build, tested through
# the transient LIBS: overlay.
PROMLIB_TARGET := $(BUILD)/prometheus.library
PROMLIB_CFLAGS := -IPrometheus/PromLib/gcc -IPrometheus/PromLib/include \
	-IPrometheus/PromLib -IPrometheus/PrometheusCard -O2 -m68020-60 \
	-noixemul -ffreestanding -fno-builtin -Wall -Wno-parentheses \
	-Wno-pointer-sign -Wno-unused-variable -Wno-discarded-qualifiers \
	$(if $(filter 1,$(PROMLIB_DEBUG)),-DDEBUG,)

$(BUILD)/promlib/start.o: src/chip/startup.c
	@mkdir -p $(dir $@)
	$(CC) -O2 -m68020-60 -noixemul -ffreestanding -c $< -o $@

$(BUILD)/promlib/driver_2.o: Prometheus/PromLib/driver_2.c \
		Prometheus/PromLib/prometheus.h Prometheus/PromLib/gcc/lists.h
	@mkdir -p $(dir $@)
	$(CC) $(PROMLIB_CFLAGS) -c $< -o $@

$(PROMLIB_TARGET): $(BUILD)/promlib/start.o $(BUILD)/promlib/driver_2.o
	$(CC) -m68020-60 -noixemul -ramiga-lib -nostartfiles -nodefaultlibs \
		$^ -lamiga -lgcc -o $(BUILD)/promlib/prometheus.library
	$(STRIP) --strip-unneeded $(BUILD)/promlib/prometheus.library -o $@

promlib: $(PROMLIB_TARGET)

$(CHIP_TARGET): $(CHIP_OBJECTS)
	$(CC) $(CHIP_LDFLAGS) $^ $(CHIP_LDLIBS) -o $(BUILD)/chip/$(CHIP_NAME)
	$(STRIP) --strip-unneeded $(BUILD)/chip/$(CHIP_NAME) -o $@

$(BUILD)/chip/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CHIP_CPPFLAGS) $(CHIP_CFLAGS) $(call warn,$<) -MMD -MP -c $< -o $@

$(CARD_TARGET): $(CARD_OBJECTS)
	$(CC) $(CARD_LDFLAGS) $^ -lamiga -lgcc -o $(BUILD)/card/Prometheus.card
	$(STRIP) --strip-unneeded $(BUILD)/card/Prometheus.card -o $@

$(BUILD)/card/%.o: $(CARD_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CARD_CPPFLAGS) $(CARD_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/tools/hw/%.o: src/hw/%.c
	@mkdir -p $(dir $@)
	$(CC) $(TOOL_CPPFLAGS) $(TOOL_CFLAGS) $(call warn,$<) -MMD -MP -c $< -o $@

$(BUILD)/tools/%.o: tools/%.c
	@mkdir -p $(dir $@)
	$(CC) $(TOOL_CPPFLAGS) $(TOOL_CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/tools/%: $(BUILD)/tools/%.o $(TOOL_COMMON_OBJECTS) $(TOOL_HW_OBJECTS)
	$(CC) $(TOOL_CFLAGS) $^ $(TOOL_LDLIBS) -o $@

$(HOST_TEST): $(HOST_SOURCES) $(wildcard src/hw/*.h src/hw/atom/*.h host/*.h)
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOST_CPPFLAGS) $(HOST_CFLAGS) -Wall -Wno-unused-parameter \
		-Wno-sign-compare $(HOST_SOURCES) -o $@

test: $(HOST_TEST)
	$(HOST_TEST) roms/cedar.rom

dist: all promlib
	rm -rf $(BUILD)/dist
	mkdir -p $(BUILD)/dist/C $(BUILD)/dist/Libs/Picasso96 \
		$(BUILD)/dist/Devs/Monitors
	cp $(TOOL_BINARIES) $(P96_TOOL_BINARIES) $(BUILD)/dist/C/
	cp $(CHIP_TARGET) $(CARD_TARGET) $(BUILD)/dist/Libs/Picasso96/
	cp $(PROMLIB_TARGET) $(BUILD)/dist/Libs/
	cp tools/eg-load $(BUILD)/dist/
	$(PYTHON) tools/make_card_icon.py \
		$(BUILD)/dist/Devs/Monitors/Evergreen.info $(ICON_TOOLTYPES)

deploy: dist
	$(PYTHON) tools/amiga.py deploy $(BUILD)/dist evg

# Release archive: Install script, chip + card + library, monitor icon,
# diagnostic tools and documentation (always the release build).
PACKAGE_NAME := Evergreen
PACKAGE_VERSION := 1.1
PACKAGE_DIR := build/package/$(PACKAGE_NAME)

package:
	$(MAKE) DEBUG= all promlib
	rm -rf build/package
	mkdir -p $(PACKAGE_DIR)/Libs/Picasso96 $(PACKAGE_DIR)/Devs/Monitors \
		$(PACKAGE_DIR)/C $(PACKAGE_DIR)/Docs
	cp dist/Install $(PACKAGE_DIR)/Install
	cp build/Evergreen.chip build/Prometheus.card $(PACKAGE_DIR)/Libs/Picasso96/
	cp build/prometheus.library $(PACKAGE_DIR)/Libs/
	cp $(patsubst build-debug/%,build/%,$(TOOL_BINARIES) $(P96_TOOL_BINARIES)) \
		$(PACKAGE_DIR)/C/
	$(PYTHON) tools/make_card_icon.py \
		$(PACKAGE_DIR)/Devs/Monitors/Evergreen.info BOARDTYPE=Prometheus
	cp README.md CHANGELOG.md THIRD_PARTY_NOTICES.txt RADEON_MICROCODE_LICENSE.txt \
		docs/*.md $(PACKAGE_DIR)/Docs/
	rm -f build/$(PACKAGE_NAME)-$(PACKAGE_VERSION).lha \
		build/$(PACKAGE_NAME)-$(PACKAGE_VERSION).zip
	-cd build/package && lha a ../$(PACKAGE_NAME)-$(PACKAGE_VERSION).lha \
		$(PACKAGE_NAME) >/dev/null 2>&1 || rm -f ../$(PACKAGE_NAME)-$(PACKAGE_VERSION).lha
	cd build/package && $(PYTHON) -c "import shutil; \
		shutil.make_archive('../$(PACKAGE_NAME)-$(PACKAGE_VERSION)', 'zip', '.', '$(PACKAGE_NAME)')"
	@ls -1 build/$(PACKAGE_NAME)-$(PACKAGE_VERSION).*

-include $(CHIP_OBJECTS:.o=.d) $(TOOL_HW_OBJECTS:.o=.d) \
	$(TOOL_COMMON_OBJECTS:.o=.d) $(CARD_OBJECTS:.o=.d)

clean:
	rm -rf build build-debug
