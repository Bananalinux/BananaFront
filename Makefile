# BananaFront
#   make                  the handheld build (BOARD=rgds-plus, or BOARD=rgds): build/<board>/bananafront
#   make host             a PC build with no panel and no sound (correctness tests only): build/host/bananafront
#   make test             PC unit tests
# Builds for the handhelds through ~/overnight-2026-11-01/buildslot.sh during shared runs; -j4 at most.
BOARD ?= rgds-plus
VERSION := $(shell git describe --always --dirty 2>/dev/null || echo dev)

SRC_COMMON := src/main.c src/core.c src/util.c src/resample.c src/statefile.c src/unzip.c src/memmap.c src/input.c \
	src/frontend.c src/cpugov.c src/gpufloor.c src/archive.c src/ra.c src/menu.c src/menu_host.c src/lang.c src/pixels.c src/third_party/bcomp/bcomp.c
SRC_DEVICE := $(SRC_COMMON) src/kms.c src/shader.c src/audio.c
SRC_HOST := $(SRC_COMMON) src/video_null.c src/audio_null.c
WARN := -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-format-truncation
MENU_WARN := -Wno-misleading-indentation -Wno-unused-function -Wno-unused-variable -Wno-unused-const-variable
DEFS := -DBF_VERSION=\"$(VERSION)\" -DRC_CLIENT_SUPPORTS_HASH -DRC_DISABLE_LUA
RC := src/third_party/rcheevos
RC_SRC := $(RC)/src/rc_client.c $(RC)/src/rc_compat.c $(RC)/src/rc_util.c $(RC)/src/rc_version.c \
	$(RC)/src/rc_libretro.c $(wildcard $(RC)/src/rcheevos/*.c) $(wildcard $(RC)/src/rapi/*.c) \
	$(wildcard $(RC)/src/rhash/*.c)
RC_FLAGS := -Isrc -I$(RC)/include -DRC_DISABLE_LUA -DRC_CLIENT_SUPPORTS_HASH -w

all: device

-include $(HOME)/banana-emu/common/a55.mk

OUT := build/$(BOARD)
device: $(OUT)/bananafront
# rcheevos once per board (its own flags, warnings off: upstream code)
$(OUT)/rc/%.o: $(RC)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(A55_CFLAGS) $(RC_FLAGS) -c -o $@ $<
$(OUT)/librc.a: $(patsubst $(RC)/src/%.c,$(OUT)/rc/%.o,$(RC_SRC))
	$(AR) rcs $@ $^
$(OUT)/bananafront: $(SRC_DEVICE) src/*.h Makefile $(OUT)/librc.a
	@mkdir -p $(OUT)
	$(CC) $(A55_CFLAGS) $(A55_DRM_CFLAGS) -Isrc -I$(RC)/include -std=gnu11 $(WARN) $(MENU_WARN) $(DEFS) -o $@.new $(SRC_DEVICE) $(OUT)/librc.a \
		$(A55_LDFLAGS) -ldrm -lasound -lz -lm -ldl -lpthread
	@mv -f $@.new $@  # (whole: a test copying it meanwhile never gets half a program)
	@ls -la $@

HOSTCC ?= cc
host: build/host/bananafront
build/host/rc/%.o: $(RC)/src/%.c
	@mkdir -p $(dir $@)
	$(HOSTCC) -O1 -g $(RC_FLAGS) -c -o $@ $<
build/host/librc.a: $(patsubst $(RC)/src/%.c,build/host/rc/%.o,$(RC_SRC))
	ar rcs $@ $^
build/host/bananafront: $(SRC_HOST) src/*.h Makefile build/host/librc.a
	@mkdir -p build/host
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -Isrc -I$(RC)/include -std=gnu11 $(WARN) $(MENU_WARN) $(DEFS) -o $@ $(SRC_HOST) \
		build/host/librc.a -lz -lm -ldl -lpthread

build/host/test_unit: tests/test_unit.c tests/stub_core.c src/util.c src/resample.c src/statefile.c src/memmap.c src/pixels.c src/*.h
	@mkdir -p build/host
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 $(WARN) $(MENU_WARN) $(DEFS) -Isrc -o $@ tests/test_unit.c \
		tests/stub_core.c src/util.c src/resample.c src/statefile.c src/memmap.c src/pixels.c -lz -lm
build/host/testcore.so: tests/testcore.c src/libretro.h
	@mkdir -p build/host
	$(HOSTCC) -O1 -g -shared -fPIC -o $@ tests/testcore.c
build/host/test_gpufloor: tests/test_gpufloor.c src/gpufloor.c src/gpufloor.h
	@mkdir -p $(@D)
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 -Isrc -o $@ tests/test_gpufloor.c src/gpufloor.c

# audio.c's fast-forward mute path, against a ring buffer the test drains (no ALSA device on the host)
build/host/test_audio_mute: tests/test_audio_mute.c tests/fake_alsa.c tests/fake_alsa/alsa/asoundlib.h src/audio.c src/util.c src/resample.c src/*.h
	@mkdir -p $(@D)
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 $(WARN) $(DEFS) -Itests/fake_alsa -Isrc -o $@ \
		tests/test_audio_mute.c tests/fake_alsa.c src/audio.c src/util.c src/resample.c -lm -lpthread

# the in-game menu's text with a Korean game name (BananaLinux #349); the fonts from BananaLinux's ui/assets/rnds/fonts
# ($(BANANA_RNDS_FONTS), else a BananaLinux clone beside this one or the installed ones; skipped without them)
build/host/test_menu_cjk: tests/test_menu_cjk.c src/menu.c src/lang.c src/*.h
	@mkdir -p $(@D)
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 $(WARN) $(MENU_WARN) -Isrc -o $@ tests/test_menu_cjk.c src/lang.c -lm -lpthread
BANANA_RNDS_FONTS ?= $(firstword $(wildcard $(HOME)/BananaLinux/ui/assets/rnds/fonts) /usr/share/banana/rnds/fonts)

# keyboards in input.c: the on-screen keyboard to a computer core's keyboard only (a pipe for the device)
build/host/test_input: tests/test_input.c src/input.c src/util.c tests/stub_core.c src/*.h
	@mkdir -p $(@D)
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 $(WARN) $(DEFS) -Isrc -o $@ tests/test_input.c src/util.c \
		tests/stub_core.c -lz -lm

# banana-ui's on-screen keyboard on /dev/uinput (tests/keyboard-test.sh)
build/host/vkbd_tap: tests/vkbd_tap.c
	@mkdir -p $(@D)
	$(HOSTCC) -O1 -g -std=gnu11 -Wall -Wextra -o $@ tests/vkbd_tap.c

# unzip.c against well-formed and crafted zips
build/host/test_unzip: tests/test_unzip.c src/unzip.c src/util.c tests/stub_core.c src/*.h
	@mkdir -p $(@D)
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -std=gnu11 $(WARN) $(DEFS) -Isrc -o $@ \
		tests/test_unzip.c src/unzip.c src/util.c tests/stub_core.c -lz -lm

build/host/test_cpugov: tests/test_cpugov.c src/cpugov.c src/cpugov.h
	@mkdir -p build/host
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 -Isrc -o $@ tests/test_cpugov.c src/cpugov.c
# the in-game menu and its pop-ups in BananaOS's accent colour (menu.c built into the test: its functions are static)
build/host/test_menu_accent: tests/test_menu_accent.c src/menu.c src/lang.c src/*.h
	@mkdir -p build/host
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 $(WARN) $(MENU_WARN) $(DEFS) -Isrc -o $@ tests/test_menu_accent.c src/lang.c -lm -lpthread
# Quick settings' shader row (menu_host.c built into the test; only the functions it calls are linked)
build/host/test_menu_shader: tests/test_menu_shader.c src/menu_host.c src/util.c src/*.h
	@mkdir -p $(@D)
	$(HOSTCC) -O1 -g -std=gnu11 -ffunction-sections -fdata-sections $(WARN) $(MENU_WARN) $(DEFS) -Isrc -o $@ \
		tests/test_menu_shader.c src/util.c -Wl,--gc-sections -lz -lm
test: build/host/test_menu_shader build/host/test_unit build/host/test_cpugov build/host/test_gpufloor build/host/test_menu_cjk build/host/test_menu_accent build/host/bananafront build/host/testcore.so build/host/vkbd_tap build/host/test_input build/host/test_audio_mute build/host/test_unzip
	./build/host/test_unit
	./build/host/test_unzip
	./build/host/test_input
	./build/host/test_menu_accent
	./build/host/test_menu_shader
	./build/host/test_cpugov
	./build/host/test_gpufloor
	./build/host/test_audio_mute
	ASAN_OPTIONS=detect_leaks=0 BANANA_RNDS_FONTS=$(BANANA_RNDS_FONTS) ./build/host/test_menu_cjk; r=$$?; [ $$r = 0 ] || [ $$r = 77 ]
	tests/core-test.sh
	tests/keyboard-test.sh; r=$$?; [ $$r = 0 ] || [ $$r = 77 ]

# the shared companion code: the copies in src/third_party/bcomp follow ~/banana-emu/common/companion
sync-common:
	cp $(HOME)/banana-emu/common/companion/bcomp.[ch] $(HOME)/banana-emu/common/companion/bcomp_libretro.h src/third_party/bcomp/

clean:
	rm -rf build
.PHONY: all device host test clean sync-common
