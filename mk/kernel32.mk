# SPDX-License-Identifier: BSD-2-Clause
K32_OHCI_TEST ?= 0
K32_XHCI_TEST ?= 0
ifeq ($(K32_PROCESSES),1)
ifneq ($(K32_SHELL)$(K32_DISK),11)
$(error K32_PROCESSES requires K32_SHELL=1 K32_DISK=1)
endif
endif
ifeq ($(K32_VBE),1)
ifneq ($(K32_SHELL)$(K32_DISK),11)
$(error K32_VBE requires K32_SHELL=1 K32_DISK=1)
endif
endif
ifneq ($(K32_XHCI_TEST),0)
ifneq ($(words $(K32_XHCI_TEST)),1)
$(error unknown K32_XHCI_TEST mode)
endif
ifeq ($(filter 1 2 3 4 5 6 7 8 9 10 11 12 13 14,$(K32_XHCI_TEST)),)
$(error unknown K32_XHCI_TEST mode)
endif
ifneq ($(K32_SHELL)$(K32_DISK),11)
$(error K32_XHCI_TEST requires K32_SHELL=1 K32_DISK=1)
endif
endif
ifneq ($(K32_OHCI_TEST),0)
ifneq ($(words $(K32_OHCI_TEST)),1)
$(error unknown K32_OHCI_TEST mode)
endif
ifeq ($(filter 1 2 3 4 5 6 7,$(K32_OHCI_TEST)),)
$(error unknown K32_OHCI_TEST mode)
endif
ifneq ($(K32_SHELL)$(K32_DISK),11)
$(error K32_OHCI_TEST requires K32_SHELL=1 K32_DISK=1)
endif
endif
ifeq ($(K32_FAT16_JOURNAL),1)
ifneq ($(K32_SHELL)$(K32_DISK),11)
$(error K32_FAT16_JOURNAL requires K32_SHELL=1 K32_DISK=1)
endif
endif
ifeq ($(K32_SHELL),1)
ifneq ($(K32_DISK),1)
$(error K32_SHELL requires K32_DISK=1)
endif
endif
ifeq ($(K32_DISK),1)
K32_E820 := 1
K32_PIT := 1
K32_PMM := 1
K32_PAGING := 1
K32_USER := 1
K32_ELF32 := 1
endif
K32_LOAD_SECTORS := 32
ifeq ($(K32_ELF32),1)
ifneq ($(K32_USER),1)
$(error K32_ELF32 requires K32_USER=1)
endif
endif
ifeq ($(K32_USER),1)
ifneq ($(K32_PAGING)$(K32_PMM)$(K32_E820)$(K32_PIT),1111)
$(error K32_USER requires K32_PAGING=1 K32_PMM=1 K32_E820=1 K32_PIT=1)
endif
endif
ifeq ($(K32_PAGING),1)
ifneq ($(K32_PMM)$(K32_E820)$(K32_PIT),111)
$(error K32_PAGING requires K32_PMM=1 K32_E820=1 K32_PIT=1)
endif
endif
ifeq ($(K32_PMM),1)
ifneq ($(K32_E820)$(K32_PIT),11)
$(error K32_PMM requires K32_E820=1 and K32_PIT=1)
endif
endif
# Explicit opt-in acceptance image; original image/Classic16/Modern paths retained.
ifeq ($(K32_E820),1)
K32_EXCEPTION_TEST ?= 0
K32_BUILD := $(BUILD)/kernel32-e820$(if $(filter-out 0,$(K32_EXCEPTION_TEST)),-$(K32_EXCEPTION_TEST))
K32_PROFILE_FLAGS := -DK32_E820 -DK32_EXCEPTION_TEST=$(K32_EXCEPTION_TEST)
K32_AS_FLAGS := --defsym K32_E820=1 --defsym K32_EXCEPTION_TEST=$(K32_EXCEPTION_TEST)
ifeq ($(K32_PIT),1)
ifneq ($(K32_EXCEPTION_TEST),0)
$(error K32_PIT uses the normal E820 entry)
endif
K32_BUILD := $(BUILD)/kernel32-pit
K32_PROFILE_FLAGS += -DK32_PIT
ifeq ($(K32_PMM),1)
K32_PMM_TEST ?= 0
ifeq ($(filter $(K32_PMM_TEST),0 1 2),)
$(error unknown K32_PMM_TEST mode)
endif
K32_LOAD_SECTORS := 37
K32_BUILD := $(BUILD)/kernel32-pmm$(if $(filter-out 0,$(K32_PMM_TEST)),-$(K32_PMM_TEST))
K32_PROFILE_FLAGS += -DK32_PMM -DK32_PMM_TEST=$(K32_PMM_TEST)
ifeq ($(K32_PAGING),1)
ifneq ($(K32_PMM_TEST),0)
$(error K32_PAGING requires normal PMM mode)
endif
K32_PAGING_TEST ?= 0
ifeq ($(filter $(K32_PAGING_TEST),0 1 2 3),)
$(error unknown K32_PAGING_TEST mode)
endif
K32_LOAD_SECTORS := 44
K32_BUILD := $(BUILD)/kernel32-paging$(if $(filter-out 0,$(K32_PAGING_TEST)),-$(K32_PAGING_TEST))
K32_PROFILE_FLAGS += -DK32_PAGING -DK32_PAGING_TEST=$(K32_PAGING_TEST)
ifeq ($(K32_USER),1)
ifneq ($(K32_PAGING_TEST),0)
$(error K32_USER requires normal paging mode)
endif
K32_LOAD_SECTORS := 52
K32_BUILD := $(BUILD)/kernel32-cpl3
K32_PROFILE_FLAGS += -DK32_USER
ifeq ($(K32_ELF32),1)
K32_LOAD_SECTORS := 128
K32_BUILD := $(BUILD)/kernel32-elf32
ifeq ($(K32_BOUNDARY),1)
K32_BUILD := $(BUILD)/kernel32-elf32-boundary
K32_PROFILE_FLAGS += -DK32_BOUNDARY
endif
ifeq ($(K32_BOUNDARY),2)
K32_LOAD_SECTORS := 160
K32_BUILD := $(BUILD)/kernel32-elf32-boundary-160
K32_PROFILE_FLAGS += -DK32_BOUNDARY
endif
ifeq ($(K32_BOUNDARY),3)
K32_LOAD_SECTORS := 192
K32_BUILD := $(BUILD)/kernel32-elf32-boundary-192
K32_PROFILE_FLAGS += -DK32_BOUNDARY
endif
ifeq ($(K32_BOUNDARY),4)
K32_BUILD := $(BUILD)/kernel32-elf32-boundary-224
K32_LOAD_SECTORS := 224
K32_PROFILE_FLAGS += -DK32_BOUNDARY
endif
ifeq ($(K32_BOUNDARY),5)
K32_BUILD := $(BUILD)/kernel32-elf32-boundary-256
K32_LOAD_SECTORS := 256
K32_PROFILE_FLAGS += -DK32_BOUNDARY
endif
ifeq ($(K32_BOUNDARY),6)
K32_BUILD := $(BUILD)/kernel32-elf32-boundary-288
K32_LOAD_SECTORS := 288
K32_PROFILE_FLAGS += -DK32_BOUNDARY
endif
ifeq ($(K32_DISK),1)
K32_LOAD_SECTORS := 160
K32_BUILD := $(BUILD)/kernel32-disk
K32_PROFILE_FLAGS += -DK32_DISK
ifeq ($(K32_SHELL),1)
K32_LOAD_SECTORS := 192
K32_BUILD := $(BUILD)/kernel32-shell
K32_PROFILE_FLAGS += -DK32_SHELL
ifeq ($(K32_FAT16_JOURNAL),1)
K32_BUILD := $(BUILD)/kernel32-shell-journal
K32_PROFILE_FLAGS += -DK32_FAT16_JOURNAL
endif
ifeq ($(K32_MMIO_TEST),1)
K32_BUILD := $(K32_BUILD)-mmio
K32_PROFILE_FLAGS += -DK32_MMIO_TEST
endif
ifneq ($(K32_OHCI_TEST),0)
K32_BUILD := $(K32_BUILD)-ohci-$(K32_OHCI_TEST)
K32_PROFILE_FLAGS += -DK32_OHCI_TEST=$(K32_OHCI_TEST)
ifneq ($(filter 5 6 7,$(K32_OHCI_TEST)),)
K32_LOAD_SECTORS := $(if $(filter 7,$(K32_OHCI_TEST)),256,224)
endif
endif
ifneq ($(K32_XHCI_TEST),0)
K32_BUILD := $(K32_BUILD)-xhci-$(K32_XHCI_TEST)
K32_PROFILE_FLAGS += -DK32_XHCI_TEST=$(K32_XHCI_TEST) -DX86_XHCI_TEST=$(K32_XHCI_TEST)
ifeq ($(K32_XHCI_TEST),14)
K32_LOAD_SECTORS := 224
endif
ifneq ($(filter 5 6 7,$(K32_OHCI_TEST)),)
K32_LOAD_SECTORS := 256
endif
endif
endif
endif
K32_PROFILE_FLAGS += -DK32_ELF32 -Isdk/native32/include
endif
endif
endif
endif
endif
else
K32_BUILD := $(BUILD)/kernel32-consumer
endif
ifeq ($(K32_VM86_TEST),1)
ifneq ($(K32_E820)$(K32_USER)$(K32_ELF32)$(K32_PAGING)$(K32_PMM)$(K32_PIT),111111)
$(error K32_VM86_TEST requires the standalone ELF32 acceptance profile)
endif
ifneq ($(filter-out 0,$(K32_DISK) $(K32_BOUNDARY)),)
$(error K32_VM86_TEST requires the standalone ELF32 acceptance profile)
endif
K32_BUILD := $(K32_BUILD)-vm86
K32_PROFILE_FLAGS += -DK32_VM86 -DK32_VM86_TEST
endif
ifeq ($(K32_DOS16),1)
ifneq ($(K32_E820)$(K32_USER)$(K32_ELF32)$(K32_PAGING)$(K32_PMM)$(K32_PIT)$(K32_DISK)$(K32_SHELL),11111111)
$(error K32_DOS16 requires the Kernel32 BIOS serial shell profile)
endif
ifneq ($(filter-out 0,$(K32_VM86_TEST) $(K32_BOUNDARY) $(K32_OHCI_TEST) $(K32_XHCI_TEST)),)
$(error K32_DOS16 requires the standalone serial shell)
endif
K32_BUILD := $(K32_BUILD)-dos16
K32_PROFILE_FLAGS += -DK32_VM86 -DK32_DOS16
K32_LOAD_SECTORS := 224
endif
ifeq ($(K32_EVENT_DEADLINE_TEST),1)
ifneq ($(K32_E820)$(K32_PIT),11)
$(error K32_EVENT_DEADLINE_TEST requires K32_E820=1 K32_PIT=1)
endif
K32_BUILD := $(K32_BUILD)-event-deadline
K32_PROFILE_FLAGS += -DK32_EVENT_DEADLINE_TEST
# The guest trace needs the existing 37-sector envelope in the standalone PIT image.
ifeq ($(K32_LOAD_SECTORS),32)
K32_LOAD_SECTORS := 37
endif
endif
ifeq ($(K32_VBE),1)
K32_BUILD := $(K32_BUILD)-vbe
K32_PROFILE_FLAGS += -DK32_VBE
ifeq ($(K32_LOAD_SECTORS),192)
K32_LOAD_SECTORS := 224
endif
ifeq ($(K32_XHCI_TEST),14)
ifneq ($(filter 5 6 7,$(K32_OHCI_TEST)),)
K32_LOAD_SECTORS := 288
endif
endif
endif
ifeq ($(K32_PROCESSES),1)
K32_BUILD := $(K32_BUILD)-processes
K32_PROFILE_FLAGS += -DK32_PROCESSES
ifeq ($(K32_LOAD_SECTORS),192)
K32_LOAD_SECTORS := 224
endif
ifeq ($(K32_XHCI_TEST),14)
ifneq ($(filter 5 6 7,$(K32_OHCI_TEST)),)
K32_LOAD_SECTORS := 288
endif
endif
endif
ifeq ($(K32_RELEASE_MEDIA),1)
ifeq ($(K32_LIBGC_MEDIA),1)
ifneq ($(K32_DISK)$(K32_SHELL)$(K32_FAT16_JOURNAL),111)
$(error the libgc media requires the journaled shell)
endif
K32_BUILD := $(K32_BUILD)-gc
K32_APP_VOLUME := $(BUILD)/libgc32-boot.img
else
ifneq ($(K32_DISK)$(K32_SHELL)$(K32_VBE)$(K32_PROCESSES)$(K32_FAT16_JOURNAL),11111)
$(error K32_RELEASE_MEDIA requires the journaled shell with VBE and processes)
endif
K32_BUILD := $(K32_BUILD)-media
K32_APP_VOLUME = $(K32_BUILD)/boot-apps32.img
endif
K32_PROFILE_FLAGS += -DK32_RELEASE_MEDIA
endif
ifeq ($(K32_PAE),1)
ifneq ($(K32_DISK)$(K32_SHELL),11)
$(error K32_PAE=1 requires K32_DISK=1 K32_SHELL=1)
endif
ifeq ($(K32_DOS16),1)
$(error K32_DOS16 requires the non-PAE VM86 backend)
endif
K32_BUILD := $(K32_BUILD)-pae
K32_PROFILE_FLAGS += -DK32_PAE
ifeq ($(K32_LOAD_SECTORS),192)
K32_LOAD_SECTORS := 224
endif
endif
ifeq ($(K32_ELF32),1)
K32_PROFILE_FLAGS += -I$(K32_BUILD)
endif
K32_ADMISSION_END := $(if $(filter 192 224 256 288,$(K32_LOAD_SECTORS)),0x44000,0x34000)
K32_CFLAGS := $(COMP_CFLAGS) -std=c11 -m32 -march=i386 -mtune=i386 -msoft-float -mno-sse -mno-mmx -fno-pie -fno-pic -ffunction-sections -fdata-sections -fstack-usage -Ikernel/portable/include -Ikernel/core/src
K32_COMMON := kernel/portable/src/memory.c kernel/portable/src/services.c kernel/portable/src/diagnostics.c
K32_SRC := $(K32_COMMON) kernel/core/src/shared_consumer.c kernel/platform/i386/consumer.c third_party/picolibc/string/memset.c third_party/picolibc/string/strlen.c
K32_OBJ := $(addprefix $(K32_BUILD)/,$(K32_SRC:.c=.o)) $(K32_BUILD)/entry.o
.PHONY: kernel32-consumer-image kernel32-consumer-test kernel32-consumer-host-test
.PHONY: kernel32-vbe-host-test
$(BUILD)/kernel32-vbe-host: kernel/tests/kernel32_vbe_test.c kernel/platform/i386/vbe.c kernel/platform/i386/vbe.h kernel/portable/src/framebuffer.c kernel/portable/include/bsd/kernel.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined -Ikernel/portable/include $(filter %.c,$^) -o $@
kernel32-vbe-host-test: $(BUILD)/kernel32-vbe-host
	UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_kernel32_vbe.rb $< --require-yjit
	UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_kernel32_vbe.rb $<
$(K32_BUILD)/%.o: %.c mk/kernel32.mk
	@mkdir -p $(@D)
	$(CC) $(K32_CFLAGS) $(K32_PROFILE_FLAGS) -MMD -MP -c $< -o $@
$(K32_BUILD)/entry.o: kernel/platform/i386/consumer_entry.S mk/kernel32.mk
	@mkdir -p $(@D)
	$(AS) --32 $(K32_AS_FLAGS) $< -o $@
$(K32_BUILD)/kernel.elf: $(K32_OBJ) kernel/core/consumer.ld mk/kernel32.mk
	$(LD) -m elf_i386 --gc-sections -z noexecstack --defsym __kernel_load_sectors=$(K32_LOAD_SECTORS) --defsym __bios_admission_end=$(K32_ADMISSION_END) -T kernel/core/consumer.ld -nostdlib -Map=$(K32_BUILD)/kernel.map -o $@ $(K32_OBJ)
$(K32_BUILD)/kernel.bin: $(K32_BUILD)/kernel.elf
	$(OBJCOPY) -O binary $< $@
	@test -s $@ && test "$$(wc -c < $@)" -le "$$((512 * $(K32_LOAD_SECTORS)))" || (echo 'Kernel32 empty or exceeds $(K32_LOAD_SECTORS)-sector bootloader limit'; exit 1)
$(K32_BUILD)/boot.bin: $(BUILD)/boot.bin
	@mkdir -p $(@D)
	cp $< $@
kernel32-consumer-image: $(K32_BUILD)/boot.bin $(K32_BUILD)/kernel.bin
	dd if=/dev/zero of=$(K32_BUILD)/elf-dos-1.0.0-floppy.img bs=512 count=2880 status=none
	dd if=$(K32_BUILD)/boot.bin of=$(K32_BUILD)/elf-dos-1.0.0-floppy.img conv=notrunc status=none
	dd if=$(K32_BUILD)/kernel.bin of=$(K32_BUILD)/elf-dos-1.0.0-floppy.img bs=512 seek=1 conv=notrunc status=none
	$(PYTHON) tools/verify_image.py $(K32_BUILD)
	$(PYTHON) tools/check_kernel32_layout.py $(K32_BUILD)
	$(PYTHON) tools/check_kernel32_code.py $(K32_BUILD)
kernel32-consumer-test: kernel32-consumer-image
	$(PYTHON) tools/test_kernel32_consumer.py $(K32_BUILD)
K32_CONSUMER_HOST_SRC := $(K32_COMMON) kernel/portable/src/block.c kernel/portable/src/fat16.c
$(K32_BUILD)/host-test: kernel/tests/shared_consumer_test.c kernel/core/src/shared_consumer.c kernel/core/src/shared_consumer.h $(K32_CONSUMER_HOST_SRC) mk/kernel32.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -ffunction-sections -fdata-sections -Ikernel/portable/include -Ikernel/core/src kernel/tests/shared_consumer_test.c kernel/core/src/shared_consumer.c $(K32_CONSUMER_HOST_SRC) -o $@
kernel32-consumer-host-test: $(K32_BUILD)/host-test
	ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 $<
-include $(K32_OBJ:.o=.d)
ifeq ($(K32_E820),1)
include mk/kernel32_e820.mk

endif

.PHONY: kernel32-shell-host-test
kernel32-shell-host-test: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined -DK32_OHCI_TEST=$(K32_OHCI_TEST) -Ikernel/portable/include -Ikernel/platform/i386 -Isdk/native32/include kernel/tests/kernel32_shell_test.c kernel/platform/i386/shell_parse.c -o $(BUILD)/kernel32-shell-host
	UBSAN_OPTIONS=halt_on_error=1 ASAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_kernel32_shell.rb $(BUILD)/kernel32-shell-host $(if $(filter 7,$(K32_OHCI_TEST)),--usb)
	UBSAN_OPTIONS=halt_on_error=1 ASAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_kernel32_shell.rb $(BUILD)/kernel32-shell-host $(if $(filter 7,$(K32_OHCI_TEST)),--usb)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined -DK32_SHELL -DK32_PROCESSES -DK32_SERIAL_HOST_TEST -Ikernel/platform/i386 -Ikernel/portable/include -Isdk/native32/include kernel/tests/kernel32_serial_test.c kernel/platform/i386/shell_serial.c kernel/platform/i386/shell_parse.c -o $(BUILD)/kernel32-serial-host
	UBSAN_OPTIONS=halt_on_error=1 ASAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_kernel32_serial.rb $(BUILD)/kernel32-serial-host
	UBSAN_OPTIONS=halt_on_error=1 ASAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_kernel32_serial.rb $(BUILD)/kernel32-serial-host

# Opt-in Native32 v2 allocator. Only the syscall adapter has an i386 wire dependency.
N32_SDK_BUILD := $(BUILD)/sdk/native32
N32_SDK_WIRE := $(N32_SDK_BUILD)/headers/bsd32-v2-wire.h
N32_SDK_IDS := $(N32_SDK_BUILD)/headers/bsd32-syscalls.h

.PHONY: native32-sdk-link-test
native32-sdk-link-test: $(BUILD)/system/lib/32/libc.so
	CC="$(CC)" LD="$(LD)" $(PYTHON) tools/test_native_sdk_link.py --bits 32 "$<"

.PHONY: native-fileman32 native-video32 native-command32
native-fileman32: $(N32_SDK_BUILD)/FILEMAN.ELF
native-video32: $(N32_SDK_BUILD)/VIDEO.ELF
native-command32: $(N32_SDK_BUILD)/COMMAND.ELF
.PHONY: native32-v2-display-probe
native32-v2-display-probe: $(N32_SDK_BUILD)/V2DISP.ELF
.PHONY: native32-v2-process-probe
native32-v2-process-probe: $(N32_SDK_BUILD)/PROC.ELF
$(N32_SDK_BUILD)/PROC.ELF: tests/native32/process.c apps/native_v2_io.h \
    sdk/native32/include/bsd/native32_v2.h sdk/native32/include/bsd/abi32.h \
    sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld \
    $(N32_SDK_WIRE) $(N32_SDK_IDS) tools/build_native32.sh tools/mark_native_elf.py
	NATIVE32_ABI=2 NATIVE32_MAIN=1 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" sh tools/build_native32.sh $< $@
$(N32_SDK_BUILD)/V2DISP.ELF: tests/native32/native_v2_display.c \
    sdk/native32/include/bsd/native32_v2.h sdk/native32/include/bsd/abi32.h \
    sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld \
    $(N32_SDK_WIRE) $(N32_SDK_IDS) tools/build_native32.sh tools/mark_native_elf.py
	NATIVE32_ABI=2 NATIVE32_MAIN=1 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" sh tools/build_native32.sh $< $@
$(N32_SDK_BUILD)/FILEMAN.ELF: apps/fileman/main.c
$(N32_SDK_BUILD)/VIDEO.ELF: apps/video/main.c apps/video/ppm.h apps/native_v2_display.h
$(N32_SDK_BUILD)/COMMAND.ELF: apps/command/native32.c sdk/common/path/associations.h sdk/common/path/command_line.h sdk/native32/include/bsd/startup32.h
$(addprefix $(N32_SDK_BUILD)/,FILEMAN.ELF VIDEO.ELF COMMAND.ELF): apps/native_v2_io.h sdk/common/path/dos_path.h \
    sdk/native32/include/bsd/dos_path.h sdk/native32/include/bsd/native32_v2.h \
    sdk/native32/include/bsd/abi32.h sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld \
    $(N32_SDK_WIRE) $(N32_SDK_IDS) tools/build_native32.sh tools/mark_native_elf.py
	NATIVE32_ABI=2 NATIVE32_MAIN=1 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" sh tools/build_native32.sh $(filter apps/%.c,$^) $@

ifeq ($(K32_SHELL),1)
ifeq ($(K32_VBE),1)
N32_APP_DISK_PROFILE := --native32-vbe
N32_APP_DISK_VIDEO := $(N32_SDK_BUILD)/VIDEO.ELF
else
N32_APP_DISK_PROFILE := --native32
endif
ifeq ($(K32_PROCESSES),1)
N32_APP_DISK_COMMAND := $(N32_SDK_BUILD)/COMMAND.ELF
N32_APP_DISK_PROFILE += --command
endif
ifeq ($(K32_FAT16_JOURNAL),1)
N32_APP_DISK_COPY_CHECK := $(K32_BUILD)/COPYCHK.ELF
N32_APP_DISK_PROFILE += --copy-check $(N32_APP_DISK_COPY_CHECK)
endif
.PHONY: native-apps32
native-apps32: kernel32-disk-image $(K32_BUILD)/native-apps-b.img
$(K32_BUILD)/native-apps-b.img: $(N32_SDK_BUILD)/FILEMAN.ELF $(N32_APP_DISK_VIDEO) $(N32_APP_DISK_COMMAND) $(N32_APP_DISK_COPY_CHECK) \
    $(BUILD)/system/lib/32/libc.so $(BUILD)/system/lib/32/libm.so \
    apps/command/associations.ini \
    tools/make_native_apps_disk.py tools/make_iompilator_disk.py tools/make_test_disk.py
	$(PYTHON) tools/make_native_apps_disk.py $(N32_SDK_BUILD) $@ $(N32_APP_DISK_PROFILE) --library-dir "$(BUILD)/system/lib/32"
ifeq ($(K32_RELEASE_MEDIA),1)
$(K32_BUILD)/boot-apps32.img: $(addprefix $(N32_SDK_BUILD)/,COMMAND.ELF FILEMAN.ELF VIDEO.ELF) \
    $(K32_BUILD)/COPYCHK.ELF $(BUILD)/system/lib/32/libc.so $(BUILD)/system/lib/32/libm.so $(BOOT_APPS_TOOLS)
	$(PYTHON) tools/boot_app_volume.py "$(BUILD)" "$@" --bits 32 --sdk "$(N32_SDK_BUILD)" \
	    --copy-check "$(K32_BUILD)/COPYCHK.ELF"
endif
endif

N32_ERRNO_OBJ := $(N32_SDK_BUILD)/libc/errno.o
N32_UDIV_OBJ := $(N32_SDK_BUILD)/libc/udiv64.o
N32_HEAP_ARCHIVE := $(N32_SDK_BUILD)/libheap-v2.a
N32_HEAP_SRC := $(PICO_HEAP_COMMON)/vm_arena.c sdk/native32/heap/vm_syscalls.c
N32_HEAP_ALLOC_OBJ := $(addprefix $(BUILD)/pico32/heap/,$(addsuffix .o,$(PICO_HEAP_NAMES)))
N32_HEAP_PORT_OBJ := $(patsubst %.c,$(BUILD)/pico32/heap/%.o,$(N32_HEAP_SRC))
N32_HEAP_FLAGS := $(K32_CFLAGS) -fno-strict-aliasing $(PICO_HEAP_CPP) -Isdk/native32/include -I$(N32_SDK_BUILD)/headers

.PHONY: native32-v2-heap native32-v2-heap-probe
native32-v2-heap: $(N32_HEAP_ARCHIVE)
native32-v2-heap-probe: $(N32_SDK_BUILD)/V2HEAP.ELF

N32_SO_ARCHIVE := $(N32_SDK_BUILD)/libso-v2.a
N32_SO_DIR := sdk/common/so
N32_SO_OBJECTS := $(addprefix $(N32_SDK_BUILD)/so/,runtime.o plan.o)
N32_SO_STRINGS := $(addprefix $(BUILD)/pico32/,$(addsuffix .o,memcpy memset memcmp strcmp strcpy strlen))
.PHONY: native32-so-sdk native32-so-probe native32-so-libm-probe
native32-so-sdk: $(N32_SO_ARCHIVE)
native32-so-probe: $(N32_SDK_BUILD)/RTSO32.ELF
native32-so-libm-probe: $(N32_SDK_BUILD)/RTLIBM.ELF libm32

.PHONY: native-so-volume-host-test
native-so-volume-host-test: $(BUILD)/native32-so-volume-host-test $(BUILD)/native64-so-volume-host-test
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(BUILD)/native32-so-volume-host-test
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(BUILD)/native64-so-volume-host-test

$(BUILD)/native32-so-volume-host-test $(BUILD)/native64-so-volume-host-test: \
    tests/native_so_volume_test.c sdk/common/so/runtime.c sdk/common/so/plan.h \
    sdk/common/path/dos_path.h mk/kernel32.mk
$(BUILD)/native32-so-volume-host-test: $(N32_SDK_WIRE) sdk/native32/include/bsd/native32_so.h \
    sdk/native32/include/bsd/dos_path.h
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined \
	    -DBSD_SO_NATIVE32 -Ikernel/portable/include -Isdk/native32/include -I$(dir $(N32_SDK_WIRE)) \
	    tests/native_so_volume_test.c -o $@
$(BUILD)/native64-so-volume-host-test: $(K64_V2_WIRE) sdk/native64/include/bsd/native64_so.h \
    sdk/native64/include/bsd/dos_path.h
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined \
	    -Ikernel/portable/include -Isdk/native64/include -I$(K64_V2_HEADER_DIR) \
	    tests/native_so_volume_test.c -o $@

SO_MAP_TEST_FLAGS := -std=c11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined \
                     -DBSD_RUNTIME_SO -Ikernel/portable/include -I$(N32_SO_DIR)
$(BUILD)/native32-so-map-test $(BUILD)/native64-so-map-test: tests/native_so_map_test.c \
    kernel/portable/src/dynamic_image.c kernel/portable/src/image_internal.h \
    $(PORTABLE_HEADERS) $(N32_SO_DIR)/plan.h mk/kernel32.mk
$(BUILD)/native32-so-map-test: $(N32_SDK_WIRE) sdk/native32/include/bsd/native32_so.h
	$(HOST_CC) $(SO_MAP_TEST_FLAGS) -DK32_DISK -DBSD_SO_NATIVE32 \
	    -Isdk/native32/include -I$(dir $(N32_SDK_WIRE)) tests/native_so_map_test.c -o $@
$(BUILD)/native64-so-map-test: $(K64_V2_WIRE) sdk/native64/include/bsd/native64_so.h $(BUILD)/host-elf-bridge.a
	$(HOST_CC) $(SO_MAP_TEST_FLAGS) -Isdk/native64/include -I$(K64_V2_HEADER_DIR) \
	    tests/native_so_map_test.c $(BUILD)/host-elf-bridge.a -o $@

$(N32_SDK_BUILD)/so/runtime.o: $(N32_SO_DIR)/runtime.c
$(N32_SDK_BUILD)/so/plan.o: kernel/portable/src/dynamic_image.c
$(N32_SO_OBJECTS): $(N32_SO_DIR)/plan.h sdk/native32/include/bsd/native32_so.h \
    $(N32_SDK_WIRE) $(N32_SDK_IDS) mk/kernel32.mk
	@mkdir -p $(@D)
	$(CC) $(K32_CFLAGS) -I$(N32_SO_DIR) -Isdk/native32/include -I$(N32_SDK_BUILD)/headers \
	    -DK32_DISK -DBSD_RUNTIME_SO -DBSD_SO_NATIVE32 -MMD -MP -c $(filter %.c,$^) -o $@
-include $(N32_SO_OBJECTS:.o=.d)
$(N32_SO_ARCHIVE): $(N32_SO_OBJECTS) $(N32_SO_STRINGS)
	rm -f $@.tmp
	$(AR) rcsD $@.tmp $^
	mv $@.tmp $@

$(N32_SDK_BUILD)/RTSO32.ELF: tests/native32/native_so.c tests/native_so_region_slots.h \
    tests/picolibc_sort_checks.h $(N32_SO_ARCHIVE) \
    $(wildcard sdk/native32/include/bsd/*.h) sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld \
    $(N32_SDK_WIRE) $(N32_SDK_IDS) tools/build_native32.sh tools/mark_native_elf.py
	NATIVE32_ABI=2 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" sh tools/build_native32.sh $< $@ $(N32_SO_ARCHIVE)

$(N32_SDK_BUILD)/RTLIBM.ELF: tests/native_so_libm.c $(N32_SO_ARCHIVE) \
    $(wildcard sdk/native32/include/bsd/*.h) sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld \
    $(N32_SDK_WIRE) $(N32_SDK_IDS) tools/build_native32.sh tools/mark_native_elf.py
	NATIVE32_ABI=2 NATIVE32_FPU=1 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $< $@ $(N32_SO_ARCHIVE)

.PHONY: native32-v2-vm-probe
native32-v2-vm-probe: $(N32_SDK_BUILD)/V2VM.ELF

$(N32_SDK_BUILD)/V2VM.ELF: tests/native32/native_v2_regions.c $(N32_SDK_WIRE) $(N32_SDK_IDS) \
    sdk/native32/include/bsd/native32_v2.h sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld \
    tools/build_native32.sh tools/mark_native_elf.py mk/kernel32.mk
	NATIVE32_ABI=2 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" sh tools/build_native32.sh $< $@

$(N32_SDK_IDS): abi/syscalls.csv tools/gen_native32_syscalls.py
	@mkdir -p $(@D)
	$(PYTHON) tools/gen_native32_syscalls.py $< $@
$(N32_SDK_WIRE): abi/syscalls.csv abi/native32-v2.json tools/gen_native32_v2.py
	@mkdir -p $(@D)
	$(PYTHON) tools/gen_native32_v2.py $(word 1,$^) $(word 2,$^) $@

$(N32_HEAP_ALLOC_OBJ): $(BUILD)/pico32/heap/%.o: $(PICO_HEAP_DIR)/%.c mk/kernel32.mk mk/components.mk
	@mkdir -p $(@D)
	$(CC) $(N32_HEAP_FLAGS) $(PICO_HEAP_PORT) -MMD -MP -c $< -o $@
$(N32_HEAP_PORT_OBJ): $(BUILD)/pico32/heap/%.o: %.c mk/kernel32.mk mk/components.mk
	@mkdir -p $(@D)
	$(CC) $(N32_HEAP_FLAGS) -MMD -MP -c $< -o $@
$(BUILD)/pico32/heap/sdk/native32/heap/vm_syscalls.o: $(N32_SDK_WIRE) $(N32_SDK_IDS)
$(N32_ERRNO_OBJ) $(N32_UDIV_OBJ): $(N32_SDK_BUILD)/libc/%.o: sdk/native32/libc/%.c mk/kernel32.mk mk/components.mk
	@mkdir -p $(@D)
	$(CC) $(K32_CFLAGS) -Isdk/native32/include -I$(N32_SDK_BUILD)/headers -MMD -MP -c $< -o $@
$(N32_ERRNO_OBJ): $(N32_SDK_IDS)
-include $(N32_ERRNO_OBJ:.o=.d) $(N32_UDIV_OBJ:.o=.d)
-include $(N32_HEAP_ALLOC_OBJ:.o=.d) $(N32_HEAP_PORT_OBJ:.o=.d)

$(N32_HEAP_ARCHIVE): $(N32_HEAP_ALLOC_OBJ) $(N32_HEAP_PORT_OBJ) $(N32_ERRNO_OBJ) $(addprefix $(BUILD)/pico32/,memcpy.o memset.o)
	@mkdir -p $(@D)
	rm -f $@.tmp
	$(AR) rcsD $@.tmp $^
	mv $@.tmp $@

$(N32_SDK_BUILD)/V2HEAP.ELF: tests/native32/picolibc_vm_heap_probe.c $(N32_HEAP_ARCHIVE) \
    $(wildcard sdk/native32/include/bsd/*.h) $(wildcard $(PICO_HEAP_COMMON)/include/*.h) \
    sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld $(N32_SDK_WIRE) $(N32_SDK_IDS) \
    tools/build_native32.sh tools/mark_native_elf.py $(PICO_HEAP_COMMON)/arena.h $(PICO_HEAP_COMMON)/vm_backend.h
	NATIVE32_ABI=2 NATIVE32_HEAP_LIB="$(N32_HEAP_ARCHIVE)" CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $< $@

N32_STRTOX_ARCHIVE := $(N32_SDK_BUILD)/libpico-strtox.a
N32_STRTOX_OBJ := $(patsubst %.c,$(BUILD)/strtox32/%.o,$(PICO_STRTOX_SRC))
N32_STRTOX_HEADERS := $(PICO_STRTOX_HEADERS) sdk/native32/include/bsd/stdlib.h sdk/native32/include/bsd/errno.h

.PHONY: picolibc-strtox32 native32-strtox-probe
picolibc-strtox32: $(N32_STRTOX_ARCHIVE)
native32-strtox-probe: $(addprefix $(N32_SDK_BUILD)/,STRTOX.ELF NUMHEAP.ELF DYNTOX.ELF)

$(N32_STRTOX_OBJ): $(BUILD)/strtox32/%.o: %.c $(N32_STRTOX_HEADERS) mk/kernel32.mk mk/components.mk
	@mkdir -p $(@D)
	$(CC) $(K32_CFLAGS) -Isdk/native32/include -I$(PICO_STRTOX_PORT) -MMD -MP -c $< -o $@
-include $(N32_STRTOX_OBJ:.o=.d)
$(N32_STRTOX_ARCHIVE): $(N32_STRTOX_OBJ) $(call native_float_objects,32,static) $(N32_UDIV_OBJ) $(N32_ERRNO_OBJ)
	@mkdir -p $(@D)
	rm -f $@.tmp
	$(AR) rcsD $@.tmp $^
	mv $@.tmp $@

N32_STRTOX_PROBE_DEPS := tests/picolibc_strtox_checks.h $(N32_STRTOX_HEADERS) \
    $(wildcard sdk/native32/include/bsd/*.h) sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld \
    $(N32_SDK_WIRE) $(N32_SDK_IDS) tools/build_native32.sh tools/mark_native_elf.py
$(N32_SDK_BUILD)/STRTOX.ELF: tests/native32/picolibc_strtox_probe.c $(N32_STRTOX_PROBE_DEPS) $(N32_STRTOX_ARCHIVE)
	NATIVE32_ABI=2 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $< $@ $(N32_STRTOX_ARCHIVE)
$(N32_SDK_BUILD)/NUMHEAP.ELF: tests/native32/picolibc_strtox_heap_probe.c tests/native32/picolibc_strtox_probe.c \
    $(N32_STRTOX_PROBE_DEPS) $(N32_STRTOX_ARCHIVE) $(N32_HEAP_ARCHIVE) $(wildcard $(PICO_HEAP_COMMON)/include/*.h)
	NATIVE32_ABI=2 NATIVE32_HEAP_LIB="$(N32_HEAP_ARCHIVE)" CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $< $@ $(N32_STRTOX_ARCHIVE)
$(N32_SDK_BUILD)/DYNTOX.ELF: tests/native32/picolibc_strtox_shared_probe.c tests/native32/picolibc_strtox_probe.c \
    $(N32_STRTOX_PROBE_DEPS) $(BUILD)/system/lib/32/libc.so sdk/native32/dynamic.ld
	NATIVE32_ABI=2 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $< $@ $(BUILD)/system/lib/32/libc.so

N32_CTYPE_ARCHIVE := $(N32_SDK_BUILD)/libpico-ctype.a
N32_CTYPE_OBJ := $(addprefix $(BUILD)/ctype32/,$(addsuffix .o,$(PICO_CTYPE_NAMES)))
N32_CTYPE_HEADERS := $(PICO_CTYPE_PORT)/ctype.h sdk/native32/include/bsd/ctype.h
.PHONY: picolibc-ctype32 native32-ctype-probe native32-shared-ctype-probe
picolibc-ctype32: $(N32_CTYPE_ARCHIVE)
native32-ctype-probe: $(addprefix $(N32_SDK_BUILD)/,CTYPE.ELF CTYPEV2.ELF)
native32-shared-ctype-probe: $(addprefix $(N32_SDK_BUILD)/,DYCTYPE.ELF DYCTYPE2.ELF)

$(BUILD)/ctype32/%.o: third_party/picolibc/libc/ctype/%.c $(N32_CTYPE_HEADERS) mk/kernel32.mk mk/components.mk
	@mkdir -p $(@D)
	$(CC) $(K32_CFLAGS) -I$(PICO_CTYPE_PORT) -Isdk/native32/include -MMD -MP -c $< -o $@
-include $(N32_CTYPE_OBJ:.o=.d)
$(N32_CTYPE_ARCHIVE): $(N32_CTYPE_OBJ)
	@mkdir -p $(@D)
	rm -f $@.tmp
	$(AR) rcsD $@.tmp $^
	mv $@.tmp $@

$(N32_SDK_BUILD)/CTYPEV2.ELF: private N32_CTYPE_ABI = 2
$(N32_SDK_BUILD)/CTYPE.ELF: private N32_CTYPE_ABI = 1
$(addprefix $(N32_SDK_BUILD)/,CTYPE.ELF CTYPEV2.ELF): tests/picolibc_ctype_probe.c $(N32_CTYPE_ARCHIVE) \
    $(N32_CTYPE_HEADERS) sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld \
    $(N32_SDK_WIRE) $(N32_SDK_IDS) tools/build_native32.sh tools/mark_native_elf.py mk/kernel32.mk
	NATIVE32_ABI=$(N32_CTYPE_ABI) CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $< $@ $(N32_CTYPE_ARCHIVE)

$(N32_SDK_BUILD)/DYCTYPE.ELF: private N32_CTYPE_ABI = 1
$(N32_SDK_BUILD)/DYCTYPE2.ELF: private N32_CTYPE_ABI = 2
$(addprefix $(N32_SDK_BUILD)/,DYCTYPE.ELF DYCTYPE2.ELF): tests/picolibc_ctype_probe.c \
    $(BUILD)/system/lib/32/libc.so $(N32_CTYPE_HEADERS) sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/dynamic.ld \
    $(N32_SDK_WIRE) $(N32_SDK_IDS) tools/build_native32.sh tools/mark_native_elf.py mk/kernel32.mk
	NATIVE32_ABI=$(N32_CTYPE_ABI) CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $< $@ $(BUILD)/system/lib/32/libc.so

N32_SORT_ARCHIVE := $(N32_SDK_BUILD)/libpico-sort.a
N32_SORT_OBJ := $(addprefix $(BUILD)/sort32/,sort.o bsearch.o)
N32_SORT_HEADER := sdk/native32/include/bsd/stdlib.h
.PHONY: picolibc-sort32 native32-sort-probe
picolibc-sort32: $(N32_SORT_ARCHIVE)
native32-sort-probe: $(addprefix $(N32_SDK_BUILD)/,SORT.ELF SORTV2.ELF)

$(BUILD)/sort32/sort.o: $(PICO_SORT_PORT)/sort.c $(N32_SORT_HEADER) mk/components.mk mk/kernel32.mk
	@mkdir -p $(@D)
	$(CC) $(K32_CFLAGS) -Isdk/native32/include -MMD -MP -c $< -o $@
$(BUILD)/sort32/bsearch.o: $(PICO_BSEARCH_SRC) $(PICO_SORT_PORT)/port/stdlib.h mk/components.mk mk/kernel32.mk
	@mkdir -p $(@D)
	$(CC) $(K32_CFLAGS) -I$(PICO_SORT_PORT)/port -MMD -MP -c $< -o $@
-include $(N32_SORT_OBJ:.o=.d)
$(N32_SORT_ARCHIVE): $(N32_SORT_OBJ)
	@mkdir -p $(@D)
	rm -f $@.tmp
	$(AR) rcsD $@.tmp $^
	mv $@.tmp $@

$(N32_SDK_BUILD)/SORTV2.ELF: private N32_SORT_ABI = 2
$(N32_SDK_BUILD)/SORT.ELF: private N32_SORT_ABI = 1
$(addprefix $(N32_SDK_BUILD)/,SORT.ELF SORTV2.ELF): tests/picolibc_sort_probe.c \
    tests/picolibc_sort_checks.h $(N32_SORT_ARCHIVE) \
    $(N32_SORT_HEADER) sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld \
    $(N32_SDK_WIRE) $(N32_SDK_IDS) tools/build_native32.sh tools/mark_native_elf.py mk/kernel32.mk
	NATIVE32_ABI=$(N32_SORT_ABI) CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $< $@ $(N32_SORT_ARCHIVE)

N32_FENV_ARCHIVE := $(N32_SDK_BUILD)/libpico-fenv.a
N32_FENV_HEADER := sdk/native32/include/bsd/fenv.h
.PHONY: native32-strtof-probes
N32_STRTOF_PROBES := $(addprefix $(N32_SDK_BUILD)/,STRTOF.ELF DYNFLT.ELF RTFLT.ELF)
native32-strtof-probes: $(N32_STRTOF_PROBES)
$(N32_SDK_BUILD)/STRTOF.ELF: $(N32_STRTOX_ARCHIVE) $(N32_FENV_ARCHIVE)
$(N32_SDK_BUILD)/DYNFLT.ELF: $(BUILD)/system/lib/32/libc.so $(BUILD)/system/lib/32/libm.so sdk/native32/dynamic.ld
$(N32_SDK_BUILD)/STRTOF.ELF $(N32_SDK_BUILD)/DYNFLT.ELF: tests/native_strtof.c
$(N32_SDK_BUILD)/RTFLT.ELF: tests/native_strtof_runtime.c $(N32_SO_ARCHIVE) $(N32_FENV_ARCHIVE) sdk/native32/include/bsd/native32_so.h
$(N32_STRTOF_PROBES): tests/native_strtof_checks.h $(N32_FENV_HEADER) $(N32_STRTOX_HEADERS) \
    $(N32_SDK_WIRE) $(N32_SDK_IDS) sdk/native32/include/bsd/native32_v2.h sdk/native32/crt0.S \
    sdk/native32/v2.c sdk/native32/linker.ld tools/build_native32.sh tools/mark_native_elf.py mk/kernel32.mk
	NATIVE32_ABI=2 NATIVE32_FPU=1 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $(filter tests/%.c,$^) $@ $(filter %.a %.so,$^)
.PHONY: picolibc-fenv32 native32-rounding-probe native32-shared-rounding-probe
picolibc-fenv32: $(N32_FENV_ARCHIVE)
native32-rounding-probe: $(N32_SDK_BUILD)/ROUND.ELF
native32-shared-rounding-probe: $(N32_SDK_BUILD)/DYROUND.ELF
$(BUILD)/fenv32/rounding.o: $(PICO_FENV_SRC) $(N32_FENV_HEADER) kernel/platform/x86/cpuid32.h mk/components.mk mk/kernel32.mk
	@mkdir -p $(@D)
	$(CC) $(COMP_CFLAGS) $(PICO32_PIC_FLAGS) -msoft-float -mno-sse -mno-mmx \
	    -Isdk/native32/include -Ikernel/platform/x86 -MMD -MP -c $< -o $@
-include $(BUILD)/fenv32/rounding.d
$(N32_FENV_ARCHIVE): $(BUILD)/fenv32/rounding.o
	@mkdir -p $(@D)
	rm -f $@.tmp
	$(AR) rcsD $@.tmp $^
	mv $@.tmp $@
$(N32_SDK_BUILD)/ROUND.ELF: $(N32_FENV_ARCHIVE)
$(N32_SDK_BUILD)/DYROUND.ELF: $(BUILD)/system/lib/32/libm.so sdk/native32/dynamic.ld
$(N32_SDK_BUILD)/ROUND.ELF $(N32_SDK_BUILD)/DYROUND.ELF: tests/native32/picolibc_rounding_probe.c \
    $(N32_FENV_HEADER) sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld \
    sdk/native32/include/bsd/native32_v2.h $(N32_SDK_WIRE) $(N32_SDK_IDS) tools/build_native32.sh tools/mark_native_elf.py
	NATIVE32_ABI=2 NATIVE32_FPU=1 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $(filter tests/native32/%.c,$^) $@ $(filter %.so %.a,$^)

N32_STDIO_ARCHIVE := $(N32_SDK_BUILD)/libpico-stdio-v2.a
N32_STDIO_SRC := $(PICO_STDIO_OUTPUT_SRC) $(PICO_STDIO_INPUT_SRC) \
    $(addprefix $(PICO_STDIO_COMMON)/,console_stream.c console_v2.c stdin_v2.c write_stream.c) $(PICO_FILE_STDIO_SRC) $(PICO_FORMAT_SRC) \
    sdk/native32/stdio/v2_syscalls.c
N32_STDIO_OBJ := $(patsubst %.c,$(BUILD)/stdio32/%.o,$(N32_STDIO_SRC))
N32_STDIO_HEADERS := $(PICO_STDIO_CORE_HEADERS) sdk/native32/include/bsd/stdio.h
N32_STDIO_CPP := -Isdk/native32/include $(PICO_STDIO_VENDORS) -I$(N32_SDK_BUILD)/headers -DBSD_STDIO_NATIVE32

.PHONY: picolibc-stdio32 native32-stdio-console-probe picolibc-stdio32-console-model-test
picolibc-stdio32: $(N32_STDIO_ARCHIVE)
native32-stdio-console-probe: $(N32_SDK_BUILD)/V2STDOUT.ELF

$(N32_STDIO_OBJ): $(BUILD)/stdio32/%.o: %.c $(N32_STDIO_HEADERS) mk/kernel32.mk mk/components.mk
	@mkdir -p $(@D)
	$(CC) $(K32_CFLAGS) $(N32_STDIO_CPP) -MMD -MP -c $< -o $@
$(addprefix $(BUILD)/stdio32/$(PICO_STDIO_COMMON)/,console_v2.o stdin_v2.o file_streams.o): $(N32_SDK_WIRE) $(PICO_STDIO_CONSOLE_HEADERS)
$(BUILD)/stdio32/sdk/native32/stdio/v2_syscalls.o: $(N32_SDK_WIRE) $(N32_SDK_IDS) $(PICO_STDIO_COMMON)/v2_backend.h
$(BUILD)/stdio32/$(PICO_STDIO_COMMON)/format_engine.o: $(PICO_FORMAT_INPUTS)
$(BUILD)/stdio32/$(PICO_STDIO_COMMON)/write_stream.o: $(PICO_STDIO_FWRITE_INPUT)
-include $(N32_STDIO_OBJ:.o=.d)
$(N32_STDIO_ARCHIVE): $(N32_STDIO_OBJ) $(N32_ERRNO_OBJ) $(N32_UDIV_OBJ)
	@mkdir -p $(@D)
	rm -f $@.tmp
	$(AR) rcsD $@.tmp $^
	mv $@.tmp $@

$(BUILD)/picolibc-stdio32-console-model: $(PICO_STDIO_CONSOLE_TEST_SRC) \
    $(PICO_STDIO_CONSOLE_HEADERS) $(N32_STDIO_HEADERS) $(N32_SDK_WIRE) \
    tests/picolibc_stdio_model_symbols.h mk/kernel32.mk mk/components.mk
	$(HOST_CC) $(PICO_HEAP_SANITIZERS) $(N32_STDIO_CPP) \
	    -include tests/picolibc_stdio_model_symbols.h $(filter %.c,$^) -o $@
picolibc-stdio32-console-model-test: $(BUILD)/picolibc-stdio32-console-model
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_picolibc_stdio_console.rb $< --require-yjit
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_picolibc_stdio_console.rb $<

$(N32_SDK_BUILD)/V2STDOUT.ELF: tests/native32/picolibc_stdio_console_probe.c $(N32_STDIO_ARCHIVE) \
    $(N32_STDIO_HEADERS) $(N32_SDK_WIRE) $(N32_SDK_IDS) $(wildcard sdk/native32/include/bsd/*.h) \
    sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld tools/build_native32.sh tools/mark_native_elf.py
	NATIVE32_ABI=2 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $< $@ $(N32_STDIO_ARCHIVE)

N32_STDIN_TEST_SRC := tests/picolibc_stdin_model.c $(PICO_STDIO_INPUT_SRC) \
    $(addprefix $(PICO_STDIO_SOURCE)/,ferror.c clearerr.c) \
    $(addprefix $(PICO_STDIO_COMMON)/,stdin_v2.c write_stream.c) sdk/native32/libc/errno.c

.PHONY: picolibc-stdio32-stdin-model-test native32-stdio-stdin-probe native32-stdio-usb-stdin-probe
native32-stdio-stdin-probe: $(N32_SDK_BUILD)/V2STDIN.ELF
native32-stdio-usb-stdin-probe: $(N32_SDK_BUILD)/USBIN.ELF

$(BUILD)/picolibc-stdio32-stdin-model: $(N32_STDIN_TEST_SRC) $(PICO_STDIO_FWRITE_INPUT) $(PICO_FGETS_INPUT) \
    $(PICO_STDIO_CONSOLE_HEADERS) $(N32_STDIO_HEADERS) $(N32_SDK_WIRE) $(N32_SDK_IDS) \
    sdk/native32/include/bsd/errno.h tests/picolibc_stdio_model_symbols.h mk/kernel32.mk mk/components.mk
	$(HOST_CC) $(PICO_HEAP_SANITIZERS) $(N32_STDIO_CPP) \
	    -include tests/picolibc_stdio_model_symbols.h $(N32_STDIN_TEST_SRC) -o $@
picolibc-stdio32-stdin-model-test: $(BUILD)/picolibc-stdio32-stdin-model
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_picolibc_stdin.rb $< --require-yjit
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_picolibc_stdin.rb $<

$(N32_SDK_BUILD)/V2STDIN.ELF: tests/native32/picolibc_stdin_probe.c $(N32_STDIO_ARCHIVE) \
    $(N32_STDIO_HEADERS) $(N32_SDK_WIRE) $(N32_SDK_IDS) $(wildcard sdk/native32/include/bsd/*.h) \
    sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld tools/build_native32.sh tools/mark_native_elf.py
	NATIVE32_ABI=2 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $< $@ $(N32_STDIO_ARCHIVE)

$(N32_SDK_BUILD)/USBIN.ELF: tests/native32/picolibc_usb_stdin_probe.c $(N32_STDIO_ARCHIVE) \
    $(N32_STDIO_HEADERS) $(N32_SDK_WIRE) $(N32_SDK_IDS) $(wildcard sdk/native32/include/bsd/*.h) \
    sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld tools/build_native32.sh tools/mark_native_elf.py
	NATIVE32_ABI=2 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $< $@ $(N32_STDIO_ARCHIVE)

N32_FILE_STDIO_TEST_SRC := tests/picolibc_stdio_file_model.c $(PICO_FILE_STDIO_SRC) $(PICO_STDIO_INPUT_SRC) \
    $(addprefix $(PICO_STDIO_SOURCE)/,ferror.c clearerr.c)

.PHONY: picolibc-stdio32-file-model-test native32-stdio-file-probe
native32-stdio-file-probe: $(N32_SDK_BUILD)/V2STFILE.ELF

$(BUILD)/picolibc-stdio32-file-model: $(N32_FILE_STDIO_TEST_SRC) $(PICO_FGETS_INPUT) \
    $(PICO_STDIO_COMMON)/v2_backend.h $(N32_STDIO_HEADERS) $(N32_SDK_WIRE) \
    tests/picolibc_stdio_model_symbols.h mk/kernel32.mk mk/components.mk
	$(HOST_CC) $(PICO_HEAP_SANITIZERS) $(N32_STDIO_CPP) \
	    -include tests/picolibc_stdio_model_symbols.h $(N32_FILE_STDIO_TEST_SRC) -o $@
picolibc-stdio32-file-model-test: $(BUILD)/picolibc-stdio32-file-model
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_picolibc_stdio.rb $< --handle-file --require-yjit
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_picolibc_stdio.rb $< --handle-file
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_picolibc_stdio.rb $< --handle-seek --require-yjit
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_picolibc_stdio.rb $< --handle-seek

$(N32_SDK_BUILD)/V2STFILE.ELF: tests/native32/picolibc_stdio_file_probe.c tests/picolibc_fgets_checks.h $(N32_STDIO_ARCHIVE) \
    $(N32_STDIO_HEADERS) $(N32_SDK_WIRE) $(N32_SDK_IDS) $(wildcard sdk/native32/include/bsd/*.h) \
    sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld tools/build_native32.sh tools/mark_native_elf.py
	NATIVE32_ABI=2 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $< $@ $(N32_STDIO_ARCHIVE)

.PHONY: native32-printf-probe
native32-printf-probe: $(N32_SDK_BUILD)/FMTTEST.ELF

$(N32_SDK_BUILD)/FMTTEST.ELF: tests/native32/picolibc_printf_probe.c tests/picolibc_printf_checks.h $(N32_STDIO_ARCHIVE) \
    $(N32_STDIO_HEADERS) $(N32_SDK_WIRE) $(N32_SDK_IDS) $(wildcard sdk/native32/include/bsd/*.h) \
    sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld tools/build_native32.sh tools/mark_native_elf.py
	NATIVE32_ABI=2 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $< $@ $(N32_STDIO_ARCHIVE)

.PHONY: picolibc-stdio32-update-model-test native32-stdio-update-probe
native32-stdio-update-probe: $(N32_SDK_BUILD)/V2FWR.ELF

$(BUILD)/picolibc-stdio32-update-model: $(PICO_STDIO_UPDATE_TEST_SRC) $(PICO_STDIO_FWRITE_INPUT) $(PICO_FGETS_INPUT) \
    $(PICO_STDIO_COMMON)/v2_backend.h $(N32_STDIO_HEADERS) $(N32_SDK_WIRE) \
    tests/picolibc_stdio_model_symbols.h mk/kernel32.mk mk/components.mk
	$(HOST_CC) $(PICO_HEAP_SANITIZERS) $(N32_STDIO_CPP) \
	    -include tests/picolibc_stdio_model_symbols.h $(PICO_STDIO_UPDATE_TEST_SRC) -o $@
picolibc-stdio32-update-model-test: $(BUILD)/picolibc-stdio32-update-model
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_picolibc_stdio_update.rb $< --require-yjit
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_picolibc_stdio_update.rb $<

$(N32_SDK_BUILD)/V2FWR.ELF: tests/native32/picolibc_stdio_update_probe.c $(N32_STDIO_ARCHIVE) \
    $(N32_STDIO_HEADERS) $(N32_SDK_WIRE) $(N32_SDK_IDS) $(wildcard sdk/native32/include/bsd/*.h) \
    sdk/native32/crt0.S sdk/native32/v2.c sdk/native32/linker.ld tools/build_native32.sh tools/mark_native_elf.py
	NATIVE32_ABI=2 CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
	    sh tools/build_native32.sh $< $@ $(N32_STDIO_ARCHIVE)
