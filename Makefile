# SPDX-License-Identifier: BSD-2-Clause
.DEFAULT_GOAL := iso
.DELETE_ON_ERROR:

BUILD ?= build
CROSS ?= $(if $(shell command -v i686-elf-gcc 2>/dev/null),i686-elf-)
CC = $(CROSS)gcc
AS = $(CROSS)as
LD = $(CROSS)ld
OBJCOPY = $(CROSS)objcopy
PYTHON ?= python3
XORRISO ?= xorriso
QEMU ?= qemu-system-i386
HOST_CC ?= cc
DOS_COM ?=
DESKTOP_AUTOSTART ?= never
export DOS_COM DESKTOP_AUTOSTART

COMMON_CFLAGS := -ffreestanding -fno-builtin -fno-stack-protector -fcf-protection=none \
	-fno-asynchronous-unwind-tables -Os -Wall -Wextra -Werror -D__PREFER_SIZE_OVER_SPEED \
	-Ilibc/include -m32 -march=i386 -mtune=i386
SOFT_FLOAT := -msoft-float -mno-sse -mno-mmx
K32_BUILD := $(BUILD)/kernel32-station
SDK_BUILD := $(BUILD)/native32
APP_DIR := $(BUILD)/apps
APPS := $(addprefix $(APP_DIR)/,DESKTOP.ELF COMMAND.ELF FILEMAN.ELF VIDEO.ELF COPYCHK.ELF OML.ELF)
LIBRARIES := $(addprefix $(APP_DIR)/,LIBC.SO LIBM.SO)
ISO := $(BUILD)/dos-station.iso
TEST_ISO := $(BUILD)/dos-station-test.iso

include mk/kernel32.mk
include mk/kernel32_e820.mk
include mk/native32.mk
include mk/video.mk

MEDIA_TOOL := tools/station_media.py tools/kernel32_image.py tools/make_kernel32_disk.py tools/make_test_disk.py
MEDIA_CONFIG := apps/command/associations.ini LICENSE third_party/picolibc/NOTICE \
	third_party/xorg-fixed/NOTICE third_party/dav1d/NOTICE third_party/tinf/NOTICE
MEDIA_INPUTS := $(APPS) $(LIBRARIES) $(MEDIA_TOOL) $(MEDIA_CONFIG)
CATALOG := games/README.md $(wildcard games/images/*.png)

.PHONY: iso image test audit force-station-media
iso: $(ISO)
image: $(K32_BUILD)/e820.img

# Check the requested COM file and boot setting even when timestamps match.
$(K32_BUILD)/boot-apps32.img: $(MEDIA_INPUTS) force-station-media
	@mkdir -p "$(@D)"
	$(PYTHON) tools/station_media.py volume "$(APP_DIR)" "$@" \
		$(if $(DOS_COM),--com "$$DOS_COM") --desktop-autostart "$$DESKTOP_AUTOSTART"

$(K32_BUILD)/test-apps32.img: $(K32_BUILD)/HELLO.COM $(MEDIA_INPUTS)
	$(PYTHON) tools/station_media.py volume "$(APP_DIR)" "$@" --com "$<"

$(K32_BUILD)/HELLO.COM: tests/fixtures/dos16/hello.S
$(K32_BUILD)/STDEXEC.COM: tests/fixtures/dos16/stdin_exec.S
$(K32_BUILD)/CONBREAK.COM: tests/fixtures/dos16/console_break.S
$(K32_BUILD)/HELLO.COM $(K32_BUILD)/STDEXEC.COM $(K32_BUILD)/CONBREAK.COM:
	@mkdir -p "$(@D)"
	$(AS) --32 "$<" -o "$(@:.COM=.o)"
	$(LD) -m elf_i386 -Ttext 0x100 --oformat binary -e _start -o "$@" "$(@:.COM=.o)"

$(SDK_BUILD)/elftrust-default.h: $(MEDIA_INPUTS)
	@mkdir -p "$(@D)"
	$(PYTHON) tools/station_media.py trust-header "$(APP_DIR)" "$@"

$(ISO): $(K32_BUILD)/e820.img force-station-media
$(TEST_ISO): $(K32_BUILD)/test-e820.img
$(ISO) $(TEST_ISO): $(K32_BUILD)/kernel.elf $(K32_FALLBACK)/kernel.elf $(MEDIA_TOOL) $(CATALOG)
	$(PYTHON) tools/station_media.py iso "$(XORRISO)" "$(filter %.img,$^)" \
		"$(K32_BUILD)/kernel.elf" "$(K32_FALLBACK)/kernel.elf" "$@"

audit: $(ISO)
	$(PYTHON) tools/station_media.py audit "$(XORRISO)" "$(ISO)"

test: audit $(TEST_ISO) $(K32_BUILD)/STDEXEC.COM $(K32_BUILD)/CONBREAK.COM
	$(PYTHON) tools/test_station.py "$(QEMU)" "$(TEST_ISO)" --check-com \
		--dos-exec "$(K32_BUILD)/STDEXEC.COM" --dos-console "$(K32_BUILD)/CONBREAK.COM"
