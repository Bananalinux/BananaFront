# BananaFront
#   make                  the handheld build (BOARD=rgds-plus, or BOARD=rgds): build/<board>/bananafront
#   make host             a PC build with no panel and no sound (correctness tests only): build/host/bananafront
#   make test             PC unit tests
# Builds for the handhelds through ~/overnight-2026-11-01/buildslot.sh during shared runs; -j4 at most.
BOARD ?= rgds-plus
VERSION := $(shell git describe --always --dirty 2>/dev/null || echo dev)

SRC_COMMON := src/main.c src/core.c src/util.c src/resample.c src/statefile.c src/unzip.c src/memmap.c src/input.c \
	src/frontend.c src/cpugov.c src/gpufloor.c src/archive.c src/ra.c src/menu.c src/menu_host.c src/lang.c src/third_party/bcomp/bcomp.c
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

# the Miyoo Mini Flip (SigmaStar SSD202D, 2 x Cortex-A7, 32-bit; GBA first): fbdev.c and audio_miao.c in place of KMS
# and ALSA, the Flip's key map (BF_FLIP), sound at 32 kHz. Its own toolchain (BananaLinux research/miyoo-mini-flip/
# toolchain: arm-banana-linux-gnueabihf, glibc 2.28 for the stock 4.9 kernel) on PATH, and a static zlib in FLIP_ZLIB
# (the device has none): make flip
FLIP_CC ?= arm-banana-linux-gnueabihf-gcc
FLIP_AR ?= arm-banana-linux-gnueabihf-ar
FLIP_CFLAGS ?= -O2 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard
FLIP_ZLIB ?= $(HOME)/flip-tc/zlib
SRC_FLIP := $(SRC_COMMON) src/fbdev.c src/audio_miao.c src/flipsys.c
flip: build/flip/bananafront
build/flip/rc/%.o: $(RC)/src/%.c
	@mkdir -p $(dir $@)
	$(FLIP_CC) $(FLIP_CFLAGS) $(RC_FLAGS) -c -o $@ $<
build/flip/librc.a: $(patsubst $(RC)/src/%.c,build/flip/rc/%.o,$(RC_SRC))
	$(FLIP_AR) rcs $@ $^
build/flip/bananafront: $(SRC_FLIP) src/*.h Makefile build/flip/librc.a
	@mkdir -p build/flip
	$(FLIP_CC) $(FLIP_CFLAGS) -DBF_FLIP -DBF_AUDIO_RATE=32000 -I$(FLIP_ZLIB)/include -Isrc -I$(RC)/include -std=gnu11 $(WARN) \
		$(MENU_WARN) $(DEFS) -o $@.new $(SRC_FLIP) build/flip/librc.a -L$(FLIP_ZLIB)/lib -Wl,-Bstatic -lz -Wl,-Bdynamic \
		-lm -ldl -lpthread -static-libgcc
	@mv -f $@.new $@
	@ls -la $@
# fbdev.c's drawing checked pixel by pixel under qemu-arm (no device): make flip-test [FLIP_TEST_BORDER=<752x560 png>]
# (the border checks want one; the pictures as the player sees them go to build/flip/test-out)
FLIP_TEST_BORDER ?=
build/flip/test_fbdev: tests/test_fbdev.c src/fbdev.c src/*.h Makefile
	@mkdir -p build/flip
	$(FLIP_CC) $(FLIP_CFLAGS) -DBF_FLIP -Isrc -std=gnu11 $(WARN) -Wno-unused-function -static -o $@ tests/test_fbdev.c -lm -lpthread
flip-test: build/flip/test_fbdev
	@mkdir -p build/flip/test-out
	qemu-arm -cpu cortex-a7 build/flip/test_fbdev $(FLIP_TEST_BORDER) build/flip/test-out
# the same checks on the PC without qemu (WSL 1 can't run it): the NEON through SIMDe's portable C, from a checkout of
# github.com/simd-everywhere/simde (SIMDE=; header only). On the device: copy build/flip/test_fbdev over and run it
SIMDE ?= $(HOME)/flip-src/simde
build/host/test_fbdev: tests/test_fbdev.c src/fbdev.c src/*.h tests/neon-host/arm_neon.h Makefile
	@mkdir -p build/host
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -DBF_FLIP -Itests/neon-host -I$(SIMDE) -Isrc -std=gnu11 $(WARN) \
		-Wno-unused-function -o $@ tests/test_fbdev.c -lm -lpthread
flip-test-host: build/host/test_fbdev
	@mkdir -p build/host/test-out
	./build/host/test_fbdev $(FLIP_TEST_BORDER) build/host/test-out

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

build/host/test_unit: tests/test_unit.c tests/stub_core.c src/util.c src/resample.c src/statefile.c src/memmap.c src/*.h
	@mkdir -p build/host
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 $(WARN) $(MENU_WARN) $(DEFS) -Isrc -o $@ tests/test_unit.c \
		tests/stub_core.c src/util.c src/resample.c src/statefile.c src/memmap.c -lz -lm
build/host/testcore.so: tests/testcore.c src/libretro.h
	@mkdir -p build/host
	$(HOSTCC) -O1 -g -shared -fPIC -o $@ tests/testcore.c
build/host/test_gpufloor: tests/test_gpufloor.c src/gpufloor.c src/gpufloor.h
	@mkdir -p $(@D)
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 -Isrc -o $@ tests/test_gpufloor.c src/gpufloor.c

# the in-game menu's text with a Korean game name (BananaLinux #349); the fonts from BananaLinux's ui/assets/rnds/fonts
# ($(BANANA_RNDS_FONTS), else a BananaLinux clone beside this one or the installed ones; skipped without them)
build/host/test_menu_cjk: tests/test_menu_cjk.c src/menu.c src/lang.c src/*.h
	@mkdir -p $(@D)
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 $(WARN) $(MENU_WARN) -Isrc -o $@ tests/test_menu_cjk.c src/lang.c -lm -lpthread
BANANA_RNDS_FONTS ?= $(firstword $(wildcard $(HOME)/BananaLinux/ui/assets/rnds/fonts) /usr/share/banana/rnds/fonts)
# the in-game menu on one screen (the Flip): the battery at its header's right end; fonts as test_menu_cjk
build/host/test_menu_battery: tests/test_menu_battery.c src/menu.c src/lang.c src/*.h
	@mkdir -p $(@D)
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 $(WARN) $(MENU_WARN) -Isrc -o $@ tests/test_menu_battery.c src/lang.c -lm -lpthread

# keyboards in input.c: the on-screen keyboard to a computer core's keyboard only (a pipe for the device)
build/host/test_input: tests/test_input.c src/input.c src/util.c tests/stub_core.c src/*.h
	@mkdir -p $(@D)
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 $(WARN) $(DEFS) -Isrc -o $@ tests/test_input.c src/util.c \
		tests/stub_core.c -lz -lm

# the Flip's buttons in input.c (BF_FLIP): MENU tap, MENU + Volume, Volume alone (a pipe for the device)
build/host/test_input_flip: tests/test_input_flip.c src/input.c src/util.c tests/stub_core.c src/*.h
	@mkdir -p $(@D)
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 $(WARN) $(DEFS) -DBF_FLIP -Isrc -o $@ tests/test_input_flip.c \
		src/util.c tests/stub_core.c -lz -lm

# the Flip's sound (audio_miao.c) against stand-ins for MI AO: in at -60 dB and up, down before it stops, 0 is silence
build/host/test_audio_miao: tests/test_audio_miao.c src/audio_miao.c src/resample.c src/util.c tests/stub_core.c src/*.h
	@mkdir -p $(@D)
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 $(WARN) $(DEFS) -DBF_FLIP -DBF_AUDIO_RATE=32000 -Isrc -o $@ \
		tests/test_audio_miao.c src/resample.c src/util.c tests/stub_core.c -lz -lm -ldl

# banana-ui's on-screen keyboard on /dev/uinput (tests/keyboard-test.sh)
build/host/vkbd_tap: tests/vkbd_tap.c
	@mkdir -p $(@D)
	$(HOSTCC) -O1 -g -std=gnu11 -Wall -Wextra -o $@ tests/vkbd_tap.c

build/host/test_cpugov: tests/test_cpugov.c src/cpugov.c src/cpugov.h
	@mkdir -p build/host
	$(HOSTCC) -O1 -g -fsanitize=address,undefined -std=gnu11 -Isrc -o $@ tests/test_cpugov.c src/cpugov.c
test: build/host/test_unit build/host/test_cpugov build/host/test_gpufloor build/host/test_menu_cjk build/host/bananafront build/host/testcore.so build/host/vkbd_tap build/host/test_input build/host/test_audio_miao build/host/test_menu_battery
	./build/host/test_unit
	./build/host/test_input
	./build/host/test_audio_miao
	./build/host/test_cpugov
	./build/host/test_gpufloor
	ASAN_OPTIONS=detect_leaks=0 BANANA_RNDS_FONTS=$(BANANA_RNDS_FONTS) ./build/host/test_menu_cjk; r=$$?; [ $$r = 0 ] || [ $$r = 77 ]
	@mkdir -p build/host/test-out
	ASAN_OPTIONS=detect_leaks=0 BANANA_RNDS_FONTS=$(BANANA_RNDS_FONTS) ./build/host/test_menu_battery; r=$$?; [ $$r = 0 ] || [ $$r = 77 ]
	tests/core-test.sh
	tests/keyboard-test.sh; r=$$?; [ $$r = 0 ] || [ $$r = 77 ]

# the shared companion code: the copies in src/third_party/bcomp follow ~/banana-emu/common/companion
sync-common:
	cp $(HOME)/banana-emu/common/companion/bcomp.[ch] $(HOME)/banana-emu/common/companion/bcomp_libretro.h src/third_party/bcomp/

clean:
	rm -rf build
.PHONY: all device flip flip-test flip-test-host host test clean sync-common
