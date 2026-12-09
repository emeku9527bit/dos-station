# SPDX-License-Identifier: BSD-2-Clause
# Consumer-only loader replacement; sector count follows the selected profile.
K32_PLATFORM := $(K32_BUILD)/kernel/platform/i386
K32_EXCEPTION_OBJ := $(addprefix $(K32_PLATFORM)/,boot_info.o exceptions.o exception_entry.o) $(if $(filter-out 0,$(K32_EXCEPTION_TEST)),$(K32_PLATFORM)/exception_probe.o)
K32_OBJ += $(K32_EXCEPTION_OBJ)
$(K32_BUILD)/kernel.elf: $(K32_EXCEPTION_OBJ)
$(K32_PLATFORM)/exception_entry.o: kernel/platform/i386/exceptions.S kernel/platform/i386/exception_frame.h kernel/platform/i386/user32.h mk/kernel32_e820.mk
	@mkdir -p $(@D)
	$(CC) -m32 -march=i386 $(K32_PROFILE_FLAGS) -c $< -o $@
$(K32_PLATFORM)/exception_probe.o: kernel/platform/i386/exception_probe.S mk/kernel32_e820.mk
	@mkdir -p $(@D)
	$(CC) -m32 -march=i386 $(K32_PROFILE_FLAGS) -c $< -o $@
-include $(K32_PLATFORM)/boot_info.d $(K32_PLATFORM)/exceptions.d
K32_PARTITION_FLAGS := $(if $(filter 1,$(K32_PARTITION)),--defsym K32_PARTITION=1)
K32_STAGE1_FLAGS := $(K32_PARTITION_FLAGS) --defsym K32_ADMISSION_END=$(if $(filter 1,$(K32_RELEASE_MEDIA)),0x34000,$(K32_ADMISSION_END))
K32_STAGE2_FLAGS := $(K32_PARTITION_FLAGS) --defsym K32_ADMISSION_END=$(K32_ADMISSION_END) --defsym K32_LOAD_SECTORS=$(K32_LOAD_SECTORS)
ifeq ($(K32_RELEASE_MEDIA),1)
K32_STAGE2_FLAGS += --defsym K32_RELEASE_MEDIA=1
K32_IMAGE_DEPS := $(K32_APP_VOLUME) $(BUILD)/kernel32-e820/kernel.bin
K32_IMAGE_ARGS := --applications "$(word 1,$(K32_IMAGE_DEPS))" --fallback "$(word 2,$(K32_IMAGE_DEPS))"
endif
ifeq ($(K32_VBE),1)
K32_STAGE2_FLAGS += --defsym K32_VBE=1
endif
K32_BOUNDARY_AS := $(if $(filter 1 2 3 4 5 6,$(K32_BOUNDARY)),--defsym TEST_BOUNDARY=1)
$(K32_BUILD)/stage1.o: boot/kernel32/stage1.S boot/cpu_probe.inc boot/bios_chs.inc mk/kernel32.mk mk/kernel32_e820.mk
	@mkdir -p $(@D)
	$(AS) --32 $(K32_STAGE1_FLAGS) $< -o $@
$(K32_BUILD)/stage1.bin: $(K32_BUILD)/stage1.o
	$(LD) -m elf_i386 -Ttext 0x7c00 --oformat binary -e _start -o $@ $<
	@test "$$(wc -c < $@)" -eq 512
$(K32_BUILD)/stage2.o: boot/kernel32/stage2.S boot/bios_chs.inc boot/kernel32/boot_apps.inc mk/kernel32.mk mk/kernel32_e820.mk
	@mkdir -p $(@D)
	$(AS) --32 $(K32_STAGE2_FLAGS) $(K32_BOUNDARY_AS) $< -o $@
$(K32_BUILD)/stage2.bin: $(K32_BUILD)/stage2.o
	$(LD) -m elf_i386 -Ttext 0x8000 --oformat binary -e _start -o $@ $<
	@test "$$(wc -c < $@)" -le 4096
.PHONY: kernel32-e820-image
kernel32-e820-image: $(K32_BUILD)/stage1.bin $(K32_BUILD)/stage2.bin $(K32_BUILD)/kernel.bin tools/kernel32_image.py $(K32_IMAGE_DEPS)
	$(PYTHON) tools/kernel32_image.py build "$(K32_BUILD)" $(K32_LOAD_SECTORS) $(K32_IMAGE_ARGS)
.PHONY: kernel32-e820-test
kernel32-e820-test: kernel32-e820-image
	cp $(K32_BUILD)/e820.img $(K32_BUILD)/bad.img
	$(AS) --32 --defsym TEST_BAD_INFO=1 boot/kernel32/stage2.S -o $(K32_BUILD)/bad.o
	$(LD) -m elf_i386 -Ttext 0x8000 --oformat binary -e _start -o $(K32_BUILD)/bad.bin $(K32_BUILD)/bad.o
	dd if=$(K32_BUILD)/bad.bin of=$(K32_BUILD)/bad.img bs=512 seek=1 conv=notrunc status=none
	$(PYTHON) tools/test_e820.py $(K32_BUILD)

$(K32_BUILD)/common-mbr.bin: boot/universal_bios.S boot/bios_chs.inc | $(BUILD)
	@mkdir -p $(@D)
	$(AS) --32 --defsym TRIAL_ADVANCED=1 $< -o $(@:.bin=.o)
	$(LD) -m elf_i386 -Ttext 0x0800 --oformat binary -e _start -o $@ $(@:.bin=.o)
.PHONY: kernel32-e820-partition-test kernel32-e820-partition-trial
kernel32-e820-partition-test:
	$(MAKE) K32_E820=1 K32_PARTITION=1 BUILD="$(BUILD)/universal-advanced" kernel32-e820-partition-trial
kernel32-e820-partition-trial: kernel32-e820-image $(K32_BUILD)/common-mbr.bin
	$(PYTHON) tools/test_advanced_partition.py "$(K32_BUILD)"

.PHONY: kernel32-exception-test kernel32-exception-host-test
kernel32-exception-test:
	for mode in 0 1 2 3 4; do $(MAKE) K32_EXCEPTION_TEST=$$mode kernel32-e820-image || exit; done
	$(PYTHON) tools/test_kernel32_exceptions.py $(BUILD)
	for directory in $(BUILD)/kernel32-e820 $(BUILD)/kernel32-e820-[1-4]; do $(PYTHON) tools/check_kernel32_code.py "$$directory" || exit; done

kernel32-exception-host-test: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g kernel/tests/kernel32_exception_test.c kernel/platform/i386/exceptions.c -o $(BUILD)/kernel32-exception-host
	$(BUILD)/kernel32-exception-host

ifeq ($(K32_PIT),1)
K32_OBJ += $(K32_PLATFORM)/pit.o
$(K32_BUILD)/kernel.elf: $(K32_PLATFORM)/pit.o
-include $(K32_PLATFORM)/pit.d

.PHONY: kernel32-pit-test
kernel32-pit-test: kernel32-e820-image
	$(PYTHON) tools/test_kernel32_pit.py $(K32_BUILD)
	$(PYTHON) tools/check_kernel32_code.py $(K32_BUILD)
ifeq ($(K32_EVENT_DEADLINE_TEST),1)
.PHONY: kernel32-event-deadline-boot-test
kernel32-event-deadline-boot-test: kernel32-e820-image
	$(PYTHON) tools/test_kernel32_pit.py $(K32_BUILD) --event-deadline --load-sectors $(K32_LOAD_SECTORS)
	$(PYTHON) tools/check_kernel32_code.py $(K32_BUILD)
	ruby --yjit tools/check_scheduler_events.rb --guest $(K32_BUILD)/evidence --require-yjit
	ruby --disable-yjit tools/check_scheduler_events.rb --guest $(K32_BUILD)/evidence
endif
endif


.PHONY: kernel32-pit-host-test
kernel32-pit-host-test: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -Ikernel/portable/include kernel/tests/kernel32_pit_test.c $(PORTABLE_SRC) -o $(BUILD)/kernel32-pit-host
	$(BUILD)/kernel32-pit-host </dev/null

ifeq ($(K32_PMM),1)
K32_PMM_OBJ := $(addprefix $(K32_PLATFORM)/,pmm_boot.o pmm_plan.o)
K32_OBJ += $(K32_PMM_OBJ)
$(K32_BUILD)/kernel.elf: $(K32_PMM_OBJ)
-include $(K32_PMM_OBJ:.o=.d)
endif

ifeq ($(K32_PMM),1)
.PHONY: kernel32-pmm-test
kernel32-pmm-test:
	for mode in 0 1 2; do $(MAKE) K32_PMM_TEST=$$mode kernel32-e820-image || exit; done
	$(PYTHON) tools/test_kernel32_pmm.py $(BUILD)
	for d in $(BUILD)/kernel32-pmm $(BUILD)/kernel32-pmm-[12]; do $(PYTHON) tools/check_kernel32_code.py "$$d" || exit; done
endif

.PHONY: kernel32-pmm-host-test
kernel32-pmm-host-test: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -Ikernel/portable/include kernel/tests/kernel32_pmm_test.c kernel/platform/i386/pmm_plan.c kernel/portable/src/memory.c -o $(BUILD)/kernel32-pmm-host
	$(BUILD)/kernel32-pmm-host </dev/null

ifeq ($(K32_PAGING),1)
K32_VM_OBJ := $(addprefix $(K32_PLATFORM)/,vm32.o paging_boot.o)
ifneq ($(filter 1 2,$(K32_PAGING_TEST)),)
K32_VM_OBJ += $(K32_PLATFORM)/paging_probe.o
endif
K32_OBJ += $(K32_VM_OBJ)
$(K32_BUILD)/kernel.elf: $(K32_VM_OBJ)
$(K32_PLATFORM)/paging_probe.o: kernel/platform/i386/paging_probe.S
	$(CC) -m32 -march=i386 $(K32_PROFILE_FLAGS) -c $< -o $@
-include $(K32_VM_OBJ:.o=.d)
endif

ifeq ($(K32_PAGING),1)
.PHONY: kernel32-paging-test
kernel32-paging-test:
	for mode in 0 1 2 3; do $(MAKE) K32_PAGING_TEST=$$mode kernel32-e820-image || exit; done
	$(PYTHON) tools/test_kernel32_paging.py $(BUILD)
	for d in $(BUILD)/kernel32-paging $(BUILD)/kernel32-paging-[123]; do $(PYTHON) tools/check_kernel32_code.py "$$d" || exit; done
endif

.PHONY: kernel32-paging-host-test
kernel32-paging-host-test: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -Ikernel/portable/include kernel/tests/kernel32_paging_test.c kernel/platform/i386/vm32.c kernel/portable/src/memory.c -o $(BUILD)/kernel32-paging-host
	$(BUILD)/kernel32-paging-host </dev/null

.PHONY: kernel32-pae-host-test
kernel32-pae-host-test: $(BUILD)/kernel32-pae-host
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $<
$(BUILD)/kernel32-pae-host: kernel/tests/kernel32_pae_test.c kernel/platform/i386/vm32.c \
    kernel/platform/i386/vm32.h kernel/platform/i386/paging32.h kernel/portable/src/memory.c \
    kernel/portable/src/image.c kernel/portable/include/bsd/kernel.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
	    -DK32_USER -DK32_ELF32 -DK32_PAE -Ikernel/portable/include $(filter %.c,$^) -o $@

ifeq ($(K32_USER),1)
K32_USER_OBJ := $(addprefix $(K32_PLATFORM)/,user_boot.o user_protocol.o user_entry.o user_fixture.o fpu.o) $(K32_BUILD)/third_party/picolibc/string/memcpy.o
ifneq ($(filter 1,$(K32_VM86_TEST) $(K32_DOS16)),)
K32_USER_OBJ += $(K32_PLATFORM)/dos16.o
endif
ifeq ($(K32_VM86_TEST),1)
K32_USER_OBJ += $(K32_BUILD)/dos21-fixture.o
endif
ifneq ($(filter 1,$(K32_VM86_TEST) $(K32_DOS16)),)
$(K32_BUILD)/dos21-fixture.o: tests/kernel32_dos21.S
	@mkdir -p $(@D)
	$(AS) --32 $< -o $@
endif
K32_OBJ += $(K32_USER_OBJ)
$(K32_BUILD)/kernel.elf: $(K32_USER_OBJ)
$(K32_PLATFORM)/user_entry.o: kernel/platform/i386/user_entry.S kernel/platform/i386/user32.h kernel/platform/i386/exception_frame.h
	$(CC) -m32 -march=i386 $(K32_PROFILE_FLAGS) -c $< -o $@
$(K32_PLATFORM)/user_fixture.o: kernel/platform/i386/user_fixture.S kernel/platform/i386/user32.h
	$(CC) -m32 -march=i386 -c $< -o $@
-include $(K32_USER_OBJ:.o=.d)

ifeq ($(K32_ELF32),1)
K32_ELF_APP := $(K32_BUILD)/app.elf
K32_NATIVE_APP := $(K32_BUILD)/native32.elf
K32_ARGV_APP := $(K32_BUILD)/native32-argv.elf
K32_SDK_HEADERS := $(wildcard sdk/native32/include/bsd/*.h)
K32_NATIVE_IDS := $(K32_BUILD)/bsd32-syscalls.h
K32_V2_WIRE := $(K32_BUILD)/bsd32-v2-wire.h
$(K32_NATIVE_IDS): abi/syscalls.csv tools/gen_native32_syscalls.py
	@mkdir -p $(@D)
	$(PYTHON) tools/gen_native32_syscalls.py $< $@
$(K32_BUILD)/native32-main.o: apps/native32-smoke/main.c sdk/native32/include/bsd/native32.h sdk/native32/include/bsd/abi32.h $(K32_NATIVE_IDS)
	$(CC) $(K32_CFLAGS) $(K32_PROFILE_FLAGS) -c $< -o $@
$(K32_BUILD)/native32-start.o: sdk/native32/crt0.S $(K32_SDK_HEADERS) $(K32_NATIVE_IDS)
	$(CC) -m32 -march=i386 $(K32_PROFILE_FLAGS) -DBSD32_LEGACY_STARTUP -c $< -o $@
$(K32_BUILD)/native32-probes.o: apps/native32-smoke/probes.S sdk/native32/include/bsd/abi32.h $(K32_NATIVE_IDS)
	$(CC) -m32 -march=i386 $(K32_PROFILE_FLAGS) -c $< -o $@
$(K32_NATIVE_APP): $(addprefix $(K32_BUILD)/,native32-start.o native32-main.o native32-probes.o) apps/native32-smoke/linker.ld tools/mark_native_elf.py
	$(LD) -m elf_i386 -T apps/native32-smoke/linker.ld -z noexecstack -Map=$(K32_BUILD)/native32.map -o $@ $(filter %.o,$^)
	$(PYTHON) tools/mark_native_elf.py $@ --elf32-compact-bss
$(K32_BUILD)/native32-metadata.h: $(K32_NATIVE_APP) tools/check_kernel32_app.py
	NM="$(NM)" $(PYTHON) tools/check_kernel32_app.py $(K32_BUILD) --native32
$(K32_BUILD)/native32-argv-main.o: apps/native32-argv/main.c $(K32_SDK_HEADERS) $(K32_NATIVE_IDS)
	$(CC) $(K32_CFLAGS) $(K32_PROFILE_FLAGS) -c $< -o $@
$(K32_BUILD)/native32-argv-start.o: sdk/native32/crt0.S $(K32_SDK_HEADERS) $(K32_NATIVE_IDS)
	$(CC) -m32 -march=i386 $(K32_PROFILE_FLAGS) -c $< -o $@
$(K32_ARGV_APP): $(addprefix $(K32_BUILD)/,native32-argv-start.o native32-argv-main.o) apps/native32-smoke/linker.ld tools/mark_native_elf.py
	$(LD) -m elf_i386 -T apps/native32-smoke/linker.ld -z noexecstack -Map=$(K32_BUILD)/native32-argv.map -o $@ $(filter %.o,$^)
	$(PYTHON) tools/mark_native_elf.py $@ --elf32-compact-bss
$(K32_BUILD)/native32-argv-metadata.h: $(K32_ARGV_APP) tools/check_kernel32_app.py
	NM="$(NM)" $(PYTHON) tools/check_kernel32_app.py $(K32_BUILD) --native32-argv
$(K32_PLATFORM)/exception_entry.o $(K32_PLATFORM)/native32.o: $(K32_NATIVE_IDS) sdk/native32/include/bsd/abi32.h
K32_ELF_OBJ := $(K32_BUILD)/kernel/portable/src/image.o $(K32_BUILD)/kernel/portable/native32/startup.o $(K32_PLATFORM)/elf_blob.o $(K32_PLATFORM)/native32.o \
               $(K32_BUILD)/third_party/picolibc/string/memcmp.o
ifeq ($(K32_DISK),1)
K32_ELF_OBJ := $(filter-out $(K32_PLATFORM)/elf_blob.o,$(K32_ELF_OBJ)) $(addprefix $(K32_PLATFORM)/,ahci.o mmio.o launch.o disk_acceptance.o) \
               $(K32_BUILD)/kernel/platform/x86/ahci.o $(addprefix $(K32_BUILD)/kernel/portable/src/,block.o fat16.o dynamic_image.o) \
               $(addprefix $(K32_BUILD)/third_party/picolibc/string/,strcmp.o strcpy.o)
ifeq ($(K32_SHELL),1)
K32_ELF_OBJ := $(filter-out $(K32_PLATFORM)/disk_acceptance.o,$(K32_ELF_OBJ)) \
               $(addprefix $(K32_PLATFORM)/,shell.o shell_parse.o shell_serial.o)
$(K32_PLATFORM)/shell.o: $(K32_NATIVE_IDS)
ifeq ($(K32_VBE),1)
K32_ELF_OBJ += $(K32_PLATFORM)/vbe.o $(K32_BUILD)/kernel/portable/src/framebuffer.o
endif
ifneq ($(K32_OHCI_TEST),0)
K32_ELF_OBJ += $(K32_BUILD)/kernel/platform/x86/ohci.o
endif
ifneq ($(K32_XHCI_TEST),0)
K32_ELF_OBJ += $(K32_BUILD)/kernel/platform/x86/xhci.o
endif
ifneq ($(filter 5 6 7,$(K32_OHCI_TEST)),)
K32_USB_SRC := kernel/platform/x86/ohci_tinyusb.c kernel/usb/msc_bridge.c $(USB_SRC)
K32_USB_OBJ := $(addprefix $(K32_BUILD)/,$(K32_USB_SRC:.c=.o))
K32_ELF_OBJ += $(K32_USB_OBJ)
$(K32_BUILD)/kernel/platform/x86/ohci.o: private K32_PROFILE_FLAGS += -DX86_OHCI_BOT
$(K32_USB_OBJ): private K32_CFLAGS += -Ikernel/usb -I$(TUSB_SRC)
$(K32_USB_OBJ): kernel/usb/tusb_config.h mk/components.mk
endif
endif
endif
K32_OBJ += $(K32_ELF_OBJ)
-include $(K32_ELF_OBJ:.o=.d)
$(K32_BUILD)/kernel.elf: $(K32_ELF_OBJ)
$(K32_BUILD)/app-start.o: apps/kernel32-smoke/start.S kernel/platform/i386/user32.h
	@mkdir -p $(@D)
	$(CC) -m32 -march=i386 -Ikernel/platform/i386 -c $< -o $@
$(K32_BUILD)/app-main.o: apps/kernel32-smoke/main.c mk/kernel32.mk
	@mkdir -p $(@D)
	$(CC) $(K32_CFLAGS) -c $< -o $@
$(K32_ELF_APP): $(K32_BUILD)/app-start.o $(K32_BUILD)/app-main.o apps/kernel32-smoke/linker.ld tools/mark_native_elf.py
	$(LD) -m elf_i386 -T apps/kernel32-smoke/linker.ld -z noexecstack -Map=$(K32_BUILD)/app.map -o $@ $(filter %.o,$^)
	$(PYTHON) tools/mark_native_elf.py $@ --elf32
$(K32_BUILD)/app-metadata.h: $(K32_ELF_APP) tools/check_kernel32_app.py
	NM="$(NM)" $(PYTHON) tools/check_kernel32_app.py $(K32_BUILD)
ifeq ($(K32_DISK),1)
$(addprefix $(K32_PLATFORM)/,user_boot.o launch.o disk_acceptance.o ahci.o): $(K32_NATIVE_IDS)
else
$(K32_PLATFORM)/user_boot.o: $(K32_BUILD)/app-metadata.h $(K32_BUILD)/native32-metadata.h $(K32_BUILD)/native32-argv-metadata.h $(K32_NATIVE_IDS)
endif
$(K32_PLATFORM)/elf_blob.o: kernel/platform/i386/elf_blob.S $(K32_ELF_APP) $(K32_NATIVE_APP) $(K32_ARGV_APP)
	@mkdir -p $(@D)
	$(CC) -m32 -march=i386 '-DK32_ELF_BLOB="$(K32_ELF_APP)"' '-DK32_NATIVE_BLOB="$(K32_NATIVE_APP)"' '-DK32_ARGV_BLOB="$(K32_ARGV_APP)"' -c $< -o $@
-include $(K32_ELF_OBJ:.o=.d)

K32_NATIVE_HOST_SRC := kernel/tests/kernel32_native32_test.c kernel/platform/i386/native32.c \
                       kernel/platform/i386/user_protocol.c kernel/platform/i386/vm32.c \
                       kernel/portable/src/memory.c kernel/portable/src/image.c
.PHONY: kernel32-native32-host-test
kernel32-native32-host-test: $(K32_NATIVE_IDS)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -DK32_USER -DK32_ELF32 -Ikernel/portable/include -Isdk/native32/include -I$(K32_BUILD) $(K32_NATIVE_HOST_SRC) -o $(BUILD)/kernel32-native32-host
	UBSAN_OPTIONS=halt_on_error=1 $(BUILD)/kernel32-native32-host
	UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_native32_spaces.rb $(BUILD)/kernel32-native32-host --require-yjit
	UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_native32_spaces.rb $(BUILD)/kernel32-native32-host
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -Ikernel/portable/include -Isdk/native32/include -Ikernel/platform/i386 kernel/tests/kernel32_startup32_test.c kernel/portable/native32/startup.c -o $(BUILD)/kernel32-startup32-host
	UBSAN_OPTIONS=halt_on_error=1 $(BUILD)/kernel32-startup32-host
	ruby tools/check_native32_startup.rb $(BUILD)/kernel32-startup32-host

.PHONY: kernel32-elf32-test
ifneq ($(filter 1 2 3 4 5 6,$(K32_BOUNDARY)),)
K32_BOUNDARY_OBJ := $(K32_BUILD)/boundary.o
K32_OBJ += $(K32_BOUNDARY_OBJ)
$(K32_BUILD)/kernel.elf: $(K32_BOUNDARY_OBJ)
$(K32_BOUNDARY_OBJ): boot/kernel32/boundary.S
	$(AS) --32 $< -o $@
$(K32_BUILD)/stage1-%.o: boot/kernel32/stage1.S boot/cpu_probe.inc mk/kernel32.mk mk/kernel32_e820.mk
	@mkdir -p $(@D)
	$(AS) --32 $(K32_STAGE1_FLAGS) --defsym $*=1 $< -o $@
$(K32_BUILD)/stage1-%.bin: $(K32_BUILD)/stage1-%.o
	$(LD) -m elf_i386 -Ttext 0x7c00 --oformat binary -e _start -o $@ $<
	@test "$$(wc -c < $@)" -eq 512
$(K32_BUILD)/stage2-%.o: boot/kernel32/stage2.S mk/kernel32.mk mk/kernel32_e820.mk
	@mkdir -p $(@D)
	$(AS) --32 $(K32_STAGE2_FLAGS) $(K32_BOUNDARY_AS) --defsym $*=1 $< -o $@
$(K32_BUILD)/stage2-%.bin: $(K32_BUILD)/stage2-%.o
	$(LD) -m elf_i386 -Ttext 0x8000 --oformat binary -e _start -o $@ $<
	@test "$$(wc -c < $@)" -le 4096
.PHONY: kernel32-boundary-test
K32_EARLY_BOUNDARY_TEST := $(if $(filter 192 224 256 288,$(K32_LOAD_SECTORS)),$(addprefix $(K32_BUILD)/stage1-,TEST_SHORT_MEMORY.bin TEST_LOW_EBDA.bin))
kernel32-boundary-test: kernel32-elf32-test $(addprefix $(K32_BUILD)/stage2-,TEST_SHORT_STACK.bin TEST_DISK_ERROR.bin) $(K32_EARLY_BOUNDARY_TEST)
	$(PYTHON) tools/test_kernel32_boundary.py $(K32_BUILD) $(K32_LOAD_SECTORS)
endif

kernel32-elf32-test: kernel32-e820-image $(K32_BUILD)/app-metadata.h
	$(PYTHON) tools/test_kernel32_user.py $(K32_BUILD) $(K32_LOAD_SECTORS) --elf32
	$(PYTHON) tools/check_kernel32_code.py $(K32_BUILD)
ifeq ($(K32_DOS16),1)
.PHONY: kernel32-dos16-test kernel32-dos16-files-test kernel32-dos16-exec-test kernel32-dos16-find-test kernel32-dos16-path-test
$(K32_BUILD)/DOS21.COM: $(K32_BUILD)/dos21-fixture.o
	$(OBJCOPY) -O binary -j .rodata.k32_dos21_fixture $< $@
$(K32_BUILD)/TAIL.COM: $(K32_BUILD)/dos21-fixture.o
	$(OBJCOPY) -O binary -j .rodata.k32_dos_tail $< $@
$(K32_BUILD)/STATE.COM: $(K32_BUILD)/dos21-fixture.o
	$(OBJCOPY) -O binary -j .rodata.k32_dos_state $< $@
$(K32_BUILD)/WRAP.COM: $(K32_BUILD)/dos21-fixture.o
	$(OBJCOPY) -O binary -j .rodata.k32_dos_wrap $< $@
kernel32-dos16-test: kernel32-e820-image $(K32_BUILD)/DOS21.COM $(K32_BUILD)/TAIL.COM $(K32_BUILD)/STATE.COM $(K32_BUILD)/WRAP.COM $(K32_BUILD)/native32.elf
	$(PYTHON) tools/test_kernel32_dos16.py $(K32_BUILD)
	$(PYTHON) tools/check_kernel32_code.py $(K32_BUILD)
$(K32_BUILD)/dos-file-fixture.o: tests/kernel32_dos_file.S
	@mkdir -p $(@D)
	$(AS) --32 $< -o $@
$(K32_BUILD)/FILE.COM: $(K32_BUILD)/dos-file-fixture.o
	$(OBJCOPY) -O binary -j .rodata.k32_dos_file $< $@
kernel32-dos16-files-test: kernel32-e820-image $(K32_BUILD)/FILE.COM $(K32_BUILD)/native32.elf
	$(PYTHON) tools/test_kernel32_dos_file.py $(K32_BUILD)
	$(PYTHON) tools/check_kernel32_code.py $(K32_BUILD)
$(K32_BUILD)/dos-exec-fixture.o: tests/kernel32_dos_exec.S
	@mkdir -p $(@D)
	$(AS) --32 $< -o $@
$(K32_BUILD)/PARENT.COM: $(K32_BUILD)/dos-exec-fixture.o
	$(OBJCOPY) -O binary -j .rodata.k32_dos_exec_parent $< $@
$(K32_BUILD)/CHILD.COM: $(K32_BUILD)/dos-exec-fixture.o
	$(OBJCOPY) -O binary -j .rodata.k32_dos_exec_child $< $@
kernel32-dos16-exec-test: kernel32-e820-image $(K32_BUILD)/PARENT.COM $(K32_BUILD)/CHILD.COM $(K32_BUILD)/native32.elf
	$(PYTHON) tools/test_kernel32_dos_exec.py $(K32_BUILD) $(if $(filter 1,$(K32_FAT16_JOURNAL)),--journal)
	$(PYTHON) tools/check_kernel32_code.py $(K32_BUILD)
$(K32_BUILD)/dos-find-fixture.o: tests/kernel32_dos_find.S
	@mkdir -p $(@D)
	$(AS) --32 $< -o $@
$(K32_BUILD)/FIND.COM: $(K32_BUILD)/dos-find-fixture.o
	$(OBJCOPY) -O binary -j .rodata.k32_dos_find_parent $< $@
$(K32_BUILD)/FINDKID.COM: $(K32_BUILD)/dos-find-fixture.o
	$(OBJCOPY) -O binary -j .rodata.k32_dos_find_child $< $@
kernel32-dos16-find-test: kernel32-e820-image $(K32_BUILD)/FIND.COM $(K32_BUILD)/FINDKID.COM $(K32_BUILD)/native32.elf
	$(PYTHON) tools/test_kernel32_dos_find.py $(K32_BUILD) $(if $(filter 1,$(K32_FAT16_JOURNAL)),--journal)
	$(PYTHON) tools/check_kernel32_code.py $(K32_BUILD)
$(K32_BUILD)/dos-path-fixture.o: tests/kernel32_dos_paths.S
	@mkdir -p $(@D)
	$(AS) --32 $< -o $@
$(K32_BUILD)/PATH.COM: $(K32_BUILD)/dos-path-fixture.o
	$(OBJCOPY) -O binary -j .rodata.k32_dos_paths $< $@
$(K32_BUILD)/PATHKID.COM: $(K32_BUILD)/dos-path-fixture.o
	$(OBJCOPY) -O binary -j .rodata.k32_dos_path_child $< $@
kernel32-dos16-path-test: kernel32-e820-image $(K32_BUILD)/PATH.COM $(K32_BUILD)/PATHKID.COM $(K32_BUILD)/native32.elf
	$(PYTHON) tools/test_kernel32_dos_paths.py $(K32_BUILD) $(if $(filter 1,$(K32_FAT16_JOURNAL)),--journal)
	$(PYTHON) tools/check_kernel32_code.py $(K32_BUILD)
ifeq ($(K32_FAT16_JOURNAL),1)
.PHONY: kernel32-dos16-write-test
.PHONY: kernel32-dos16-dir-write-test
.PHONY: kernel32-dos16-readonly-image
kernel32-dos16-readonly-image:
	$(MAKE) K32_FAT16_JOURNAL=0 kernel32-e820-image
$(K32_BUILD)/dos-dir-write-fixture.o: tests/kernel32_dos_dir_write.S
	@mkdir -p $(@D)
	$(AS) --32 $< -o $@
$(K32_BUILD)/DIRMUT.COM: $(K32_BUILD)/dos-dir-write-fixture.o
	$(OBJCOPY) -O binary -j .rodata.k32_dos_dir_write $< $@
kernel32-dos16-dir-write-test: kernel32-e820-image $(K32_BUILD)/DIRMUT.COM $(K32_BUILD)/native32.elf kernel32-dos16-readonly-image
	$(PYTHON) tools/test_kernel32_dos_dir_write.py $(K32_BUILD) $(BUILD)/kernel32-shell-dos16
	$(PYTHON) tools/check_kernel32_code.py $(K32_BUILD)
$(K32_BUILD)/dos-write-fixture.o: tests/kernel32_dos_write.S
	@mkdir -p $(@D)
	$(AS) --32 $< -o $@
$(K32_BUILD)/WRITE.COM: $(K32_BUILD)/dos-write-fixture.o
	$(OBJCOPY) -O binary -j .rodata.k32_dos_write $< $@
$(K32_BUILD)/WRCHILD.COM: $(K32_BUILD)/dos-write-fixture.o
	$(OBJCOPY) -O binary -j .rodata.k32_dos_write_child $< $@
kernel32-dos16-write-test: kernel32-e820-image $(K32_BUILD)/WRITE.COM $(K32_BUILD)/WRCHILD.COM $(K32_BUILD)/native32.elf kernel32-dos16-readonly-image
	$(PYTHON) tools/test_kernel32_dos_write.py $(K32_BUILD) $(BUILD)/kernel32-shell-dos16
	$(PYTHON) tools/check_kernel32_code.py $(K32_BUILD)
endif
endif
endif


.PHONY: kernel32-cpl3-test
kernel32-cpl3-test: kernel32-e820-image
	$(PYTHON) tools/test_kernel32_user.py $(K32_BUILD)
	$(PYTHON) tools/check_kernel32_code.py $(K32_BUILD)
endif

.PHONY: kernel32-cpl3-host-test
kernel32-cpl3-host-test: | $(BUILD)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -DK32_USER $(if $(filter 1,$(K32_ELF32)),-DK32_ELF32) -Ikernel/portable/include kernel/tests/kernel32_user_test.c kernel/platform/i386/user_protocol.c kernel/platform/i386/vm32.c kernel/portable/src/memory.c -o $(BUILD)/kernel32-cpl3-host
	$(BUILD)/kernel32-cpl3-host </dev/null

ifeq ($(K32_DISK),1)
K32_DISK_FORMAT := $(if $(filter 1,$(K32_FAT16_JOURNAL)),--journal-v2)
$(K32_BUILD)/second-main.o: apps/native32-second/main.c $(K32_SDK_HEADERS) $(K32_NATIVE_IDS)
	$(CC) $(K32_CFLAGS) $(K32_PROFILE_FLAGS) -c $< -o $@
$(K32_BUILD)/second.elf: $(K32_BUILD)/native32-argv-start.o $(K32_BUILD)/second-main.o apps/native32-smoke/linker.ld tools/mark_native_elf.py
	$(LD) -m elf_i386 -T apps/native32-smoke/linker.ld -z noexecstack -o $@ $(filter %.o,$^)
	$(PYTHON) tools/mark_native_elf.py $@ --elf32-compact-bss
.PHONY: kernel32-disk-image
kernel32-disk-image: kernel32-e820-image $(K32_ARGV_APP) $(K32_NATIVE_APP) $(K32_BUILD)/second.elf
	$(PYTHON) tools/make_kernel32_disk.py $(K32_BUILD) $(K32_BUILD)/apps.tmp $(K32_DISK_FORMAT)
	mv $(K32_BUILD)/apps.tmp $(K32_BUILD)/apps.img
	$(PYTHON) tools/check_kernel32_layout.py $(K32_BUILD) 9 $(K32_LOAD_SECTORS)
	$(PYTHON) tools/check_kernel32_code.py $(K32_BUILD)

ifeq ($(K32_SHELL),1)
.PHONY: kernel32-shell-test
kernel32-shell-test: kernel32-disk-image
	NM="$(NM)" $(PYTHON) tools/test_kernel32_shell.py $(K32_BUILD) $(K32_BUILD)/evidence
endif
endif

ifeq ($(K32_DISK),1)
K32_DISK_HOST_FLAGS := -std=c11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined -DK32_DISK -DK32_ELF32 -DK32_USER -Ikernel/portable/include -Isdk/native32/include -I$(K32_BUILD)
K32_DISK_HOST_SRC := kernel/tests/kernel32_disk_test.c kernel/platform/i386/vm32.c kernel/portable/native32/startup.c $(addprefix kernel/portable/src/,image.c memory.c block.c fat16.c dynamic_image.c)
.PHONY: kernel32-disk-host-test
kernel32-disk-host-test: kernel32-disk-image $(K32_V2_WIRE)
	$(HOST_CC) $(K32_DISK_HOST_FLAGS) -Dk_fat_reader_read=test_file_read -c kernel/platform/i386/launch.c -o $(K32_BUILD)/host-launch.o
	$(HOST_CC) $(K32_DISK_HOST_FLAGS) $(K32_DISK_HOST_SRC) $(K32_BUILD)/host-launch.o -o $(K32_BUILD)/disk-host
	UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_kernel32_disk.rb $(K32_BUILD)
	UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_kernel32_disk.rb $(K32_BUILD) --require-yjit
endif
ifeq ($(K32_DISK),1)
.PHONY: kernel32-ahci-host-test
kernel32-disk-host-test: kernel32-ahci-host-test
kernel32-ahci-host-test: | $(K32_NATIVE_IDS) $(K32_V2_WIRE)
	$(HOST_CC) $(K32_DISK_HOST_FLAGS) kernel/tests/ahci_init_test.c kernel/platform/x86/ahci.c $(addprefix kernel/portable/src/,memory.c diagnostics.c services.c block.c fat16.c) -o $(K32_BUILD)/ahci-host
	for case in range alias enomem unsupported stalled; do UBSAN_OPTIONS=halt_on_error=1 $(K32_BUILD)/ahci-host $$case || exit; done
endif

ifeq ($(K32_DISK),1)
$(K32_V2_WIRE): abi/syscalls.csv abi/native32-v2.json tools/gen_native32_v2.py
	@mkdir -p $(@D)
	$(PYTHON) tools/gen_native32_v2.py $< abi/native32-v2.json $@
$(addprefix $(K32_PLATFORM)/,native32.o launch.o user_boot.o dos16.o): $(K32_V2_WIRE)
K32_SYSTEM_VERSION := $(K32_BUILD)/bsd32-system-version.h
.PHONY: kernel32-version-refresh
$(K32_SYSTEM_VERSION): kernel32-version-refresh tools/gen_kernel32_version.py
	@mkdir -p $(@D)
	$(PYTHON) tools/gen_kernel32_version.py $@ $(notdir $(K32_BUILD))
$(K32_PLATFORM)/native32.o: $(K32_SYSTEM_VERSION)
$(K32_BUILD)/v2-start.o: sdk/native32/crt0.S $(K32_SDK_HEADERS) $(K32_NATIVE_IDS)
	$(CC) -m32 -march=i386 $(K32_PROFILE_FLAGS) -DBSD32_V2 -c $< -o $@
$(K32_BUILD)/v2-sdk.o: sdk/native32/v2.c $(K32_SDK_HEADERS) $(K32_NATIVE_IDS) $(K32_V2_WIRE)
	$(CC) $(K32_CFLAGS) $(K32_PROFILE_FLAGS) -c $< -o $@
$(K32_BUILD)/v2-probe.o: apps/native32-v2-probe/main.c $(K32_SDK_HEADERS) $(K32_NATIVE_IDS) $(K32_V2_WIRE)
	$(CC) $(K32_CFLAGS) $(K32_PROFILE_FLAGS) -c $< -o $@
$(K32_BUILD)/v2probe.elf: $(addprefix $(K32_BUILD)/,v2-start.o v2-sdk.o v2-probe.o) apps/native32-smoke/linker.ld tools/mark_native_elf.py
	$(LD) -m elf_i386 -T apps/native32-smoke/linker.ld -z noexecstack -o $@ $(filter %.o,$^)
	$(PYTHON) tools/mark_native_elf.py $@ --native32-v2

.PHONY: kernel32-v2-probe
kernel32-v2-probe: kernel32-disk-image $(K32_BUILD)/v2probe.elf
endif

ifeq ($(K32_DISK),1)
$(K32_BUILD)/v2-sum.o: apps/native32-sum/main.c apps/native32_crc32.h $(K32_SDK_HEADERS) $(K32_NATIVE_IDS) $(K32_V2_WIRE)
	$(CC) $(K32_CFLAGS) $(K32_PROFILE_FLAGS) -c $< -o $@
$(K32_BUILD)/sum32.elf: $(addprefix $(K32_BUILD)/,v2-start.o v2-sdk.o v2-sum.o) apps/native32-smoke/linker.ld tools/mark_native_elf.py
	$(LD) -m elf_i386 -T apps/native32-smoke/linker.ld -z noexecstack -o $@ $(filter %.o,$^)
	$(PYTHON) tools/mark_native_elf.py $@ --native32-v2

.PHONY: native32-copy-check
native32-copy-check: $(K32_BUILD)/COPYCHK.ELF
$(K32_BUILD)/v2-copy-check.o: apps/native32-copy-check/main.c apps/native32_crc32.h $(K32_SDK_HEADERS) $(K32_NATIVE_IDS) $(K32_V2_WIRE)
	$(CC) $(K32_CFLAGS) $(K32_PROFILE_FLAGS) -c $< -o $@
$(K32_BUILD)/COPYCHK.ELF: $(addprefix $(K32_BUILD)/,v2-start.o v2-sdk.o v2-copy-check.o) apps/native32-smoke/linker.ld tools/mark_native_elf.py
	$(LD) -m elf_i386 -T apps/native32-smoke/linker.ld -z noexecstack -o $@ $(filter %.o,$^)
	$(PYTHON) tools/mark_native_elf.py $@ --native32-v2

.PHONY: kernel32-native32-files
kernel32-native32-files: kernel32-v2-probe $(K32_BUILD)/sum32.elf
endif

ifeq ($(K32_DISK),1)
$(K32_BUILD)/v2-file-probe.o: apps/native32-v2-file-probe/main.c $(K32_SDK_HEADERS) $(K32_NATIVE_IDS) $(K32_V2_WIRE)
	$(CC) $(K32_CFLAGS) $(K32_PROFILE_FLAGS) -c $< -o $@
$(K32_BUILD)/v2file.elf: $(addprefix $(K32_BUILD)/,v2-start.o v2-sdk.o v2-file-probe.o) apps/native32-smoke/linker.ld tools/mark_native_elf.py
	$(LD) -m elf_i386 -T apps/native32-smoke/linker.ld -z noexecstack -o $@ $(filter %.o,$^)
	$(PYTHON) tools/mark_native_elf.py $@ --native32-v2
$(K32_BUILD)/native32-files.img: $(K32_BUILD)/sum32.elf tools/make_kernel32_disk.py tools/make_test_disk.py
	rm -f $@.tmp
	$(PYTHON) tools/make_kernel32_disk.py $(K32_BUILD) $@.tmp --native32-files $(K32_DISK_FORMAT)
	mv $@.tmp $@
kernel32-native32-files: $(K32_BUILD)/v2file.elf $(K32_BUILD)/native32-files.img

ifeq ($(K32_SHELL),1)
K32_LIBC := $(BUILD)/system/lib/32/libc.so
K32_LIBC_PROBE_SRC := tests/native32/picolibc_probe.c tests/test_strings.c libc/include/string.h
K32_DYNAMIC_APP_FLAGS := $(K32_CFLAGS) $(K32_PROFILE_FLAGS) -fPIE
K32_DYNAMIC_LINK_DEPS := sdk/native32/dynamic.ld tools/mark_native_elf.py mk/components.mk mk/kernel32_e820.mk
$(K32_BUILD)/libctest.o: $(K32_LIBC_PROBE_SRC) mk/kernel32_e820.mk
	$(CC) $(K32_DYNAMIC_APP_FLAGS) -c $< -o $@
$(K32_BUILD)/libcv2.o: $(K32_LIBC_PROBE_SRC) $(K32_SDK_HEADERS) $(K32_NATIVE_IDS) $(K32_V2_WIRE) mk/kernel32_e820.mk
	$(CC) $(K32_DYNAMIC_APP_FLAGS) -DBSD32_V2 -c $< -o $@
$(K32_BUILD)/libctest.elf: $(K32_BUILD)/libctest.o $(K32_BUILD)/native32-argv-start.o $(K32_LIBC) $(K32_DYNAMIC_LINK_DEPS)
	$(LD) --defsym=native_exec_base=0xe0240000 $(K32_DYNAMIC_LD) -e _start -o $@ $(filter %.o %.so,$^)
	$(PYTHON) tools/mark_native_elf.py $@ --elf32
$(K32_BUILD)/libcv2.elf: $(K32_BUILD)/libcv2.o $(K32_BUILD)/v2-start.o $(K32_BUILD)/v2-sdk.o $(K32_LIBC) $(K32_DYNAMIC_LINK_DEPS)
	$(LD) --defsym=native_exec_base=0xe0240000 $(K32_DYNAMIC_LD) -e _start -o $@ $(filter %.o %.so,$^)
	$(PYTHON) tools/mark_native_elf.py $@ --native32-v2

$(K32_BUILD)/libcsearch.o: $(K32_LIBC_PROBE_SRC) tests/picolibc_search_checks.h mk/kernel32_e820.mk
	$(CC) $(K32_DYNAMIC_APP_FLAGS) -DPICOLIBC_SEARCH -c $< -o $@
$(K32_BUILD)/libcsearch.elf: $(K32_BUILD)/libcsearch.o $(K32_BUILD)/native32-argv-start.o $(K32_LIBC) $(K32_DYNAMIC_LINK_DEPS)
	$(LD) --defsym=native_exec_base=0xe0240000 $(K32_DYNAMIC_LD) -e _start -o $@ $(filter %.o %.so,$^)
	$(PYTHON) tools/mark_native_elf.py $@ --elf32
# Reproduce the original seven-export contract for the compatibility fixture.
$(K32_BUILD)/libc-base.so: $(addprefix $(BUILD)/pico32/,$(addsuffix .o,$(PICO_NAMES))) $(K32_DYNAMIC_LINK_DEPS) tools/check_native_so.py
	$(LD) $(K32_DYNAMIC_LD) -shared -e 0 -soname LIBC.SO -o $@ $(filter %.o,$^)
	$(PYTHON) tools/check_native_so.py $@ --mark --soname LIBC.SO --exports $(PICO_NAMES)

.PHONY: kernel32-dynamic-apps
kernel32-dynamic-apps: $(addprefix $(K32_BUILD)/,libctest.elf libcv2.elf libcsearch.elf libc-base.so)

K32_GRAPH_FLAGS := $(K32_CFLAGS) $(K32_PROFILE_FLAGS) -fPIC
$(K32_BUILD)/LEAF1.o: private K32_GRAPH_STEP := 1
$(K32_BUILD)/LEAFALT.o: private K32_GRAPH_STEP := 2
$(addprefix $(K32_BUILD)/,LEAF1.o LEAFALT.o): tests/native32/link_leaf.c mk/kernel32_e820.mk
	@mkdir -p $(@D)
	$(CC) $(K32_GRAPH_FLAGS) -DGRAPH_STEP=$(K32_GRAPH_STEP) -c $< -o $@
$(addprefix $(K32_BUILD)/,LEAF1.SO LEAFALT.SO): $(K32_BUILD)/%.SO: $(K32_BUILD)/%.o $(K32_DYNAMIC_LINK_DEPS)
	$(LD) $(K32_DYNAMIC_LD) -shared -e 0 -soname LEAF1.SO -o $@ $<
	$(PYTHON) tools/mark_native_elf.py $@ --elf32-shared
$(K32_BUILD)/SIDEA.o: private K32_GRAPH_SIDE := -DGRAPH_EXPORT=graph_left -DGRAPH_BIAS=100
$(K32_BUILD)/SIDEB.o: private K32_GRAPH_SIDE := -DGRAPH_EXPORT=graph_right -DGRAPH_BIAS=200
$(addprefix $(K32_BUILD)/,SIDEA.o SIDEB.o): tests/native32/link_side.c mk/kernel32_e820.mk
	@mkdir -p $(@D)
	$(CC) $(K32_GRAPH_FLAGS) $(K32_GRAPH_SIDE) -c $< -o $@
$(addprefix $(K32_BUILD)/,SIDEA.SO SIDEB.SO): $(K32_BUILD)/%.SO: $(K32_BUILD)/%.o $(K32_BUILD)/LEAF1.SO $(K32_DYNAMIC_LINK_DEPS)
	$(LD) $(K32_DYNAMIC_LD) -shared -e 0 -soname $(@F) -o $@ $(filter %.o %.SO,$^)
	$(PYTHON) tools/mark_native_elf.py $@ --elf32-shared
$(K32_BUILD)/graph32.o: tests/native32/link_graph.c mk/kernel32_e820.mk
	@mkdir -p $(@D)
	$(CC) $(K32_DYNAMIC_APP_FLAGS) -c $< -o $@
$(K32_BUILD)/GRAPH32.ELF: $(K32_BUILD)/native32-argv-start.o $(K32_BUILD)/graph32.o $(addprefix $(K32_BUILD)/,SIDEA.SO SIDEB.SO) $(K32_DYNAMIC_LINK_DEPS)
	$(LD) --defsym=native_exec_base=0xe0240000 $(K32_DYNAMIC_LD) -rpath-link $(K32_BUILD) -e _start -o $@ $(filter %.o %.SO,$^)
	$(PYTHON) tools/mark_native_elf.py $@ --elf32

.PHONY: kernel32-dynamic-graph-apps
kernel32-dynamic-graph-apps: $(K32_BUILD)/GRAPH32.ELF $(K32_BUILD)/LEAFALT.SO

$(K32_BUILD)/libmtest.o: tests/native32/picolibc_math.c tests/picolibc_libm_flags.h libc/include/math.h \
                         $(K32_SDK_HEADERS) $(K32_NATIVE_IDS) $(K32_V2_WIRE) mk/kernel32_e820.mk mk/components.mk
	$(CC) $(K32_DYNAMIC_APP_FLAGS) $(K32_X87_FLAGS) -c $< -o $@
$(K32_BUILD)/libmtrap.o: tests/picolibc_libm_trap.S
	@mkdir -p $(@D)
	$(CC) -m32 -march=i386 -c $< -o $@
$(addprefix $(K32_BUILD)/,libmtest.elf libmtrap.elf): $(K32_BUILD)/%.elf: $(K32_BUILD)/%.o \
    $(K32_BUILD)/v2-start.o $(K32_BUILD)/v2-sdk.o $(BUILD)/system/lib/32/libm.so $(K32_DYNAMIC_LINK_DEPS)
	$(LD) --defsym=native_exec_base=0xe0240000 $(K32_DYNAMIC_LD) -e _start -o $@ $(filter %.o %.so,$^)
	$(PYTHON) tools/mark_native_elf.py $@ --native32-v2

.PHONY: kernel32-libm-app
kernel32-libm-app: $(K32_BUILD)/libmtest.elf $(K32_BUILD)/libmtrap.elf
endif
endif

ifeq ($(K32_DISK),1)
.PHONY: kernel32-native32-v2-host-test
ifeq ($(K32_VBE),1)
.PHONY: kernel32-native32-display-host-test
kernel32-native32-display-host-test: $(K32_NATIVE_IDS) $(K32_V2_WIRE) $(K32_SYSTEM_VERSION)
	$(HOST_CC) $(K32_DISK_HOST_FLAGS) -DK32_VBE $(K32_NATIVE_HOST_SRC) $(addprefix kernel/portable/src/,block.c fat16.c framebuffer.c) -o $(K32_BUILD)/v2-display-host
	UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_native64_v2_display.rb $(K32_BUILD)/v2-display-host --native32 --require-yjit
	UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_native64_v2_display.rb $(K32_BUILD)/v2-display-host --native32
endif
kernel32-native32-v2-host-test: $(K32_NATIVE_IDS) $(K32_V2_WIRE) $(K32_SYSTEM_VERSION)
	$(HOST_CC) $(K32_DISK_HOST_FLAGS) $(K32_NATIVE_HOST_SRC) kernel/portable/src/block.c kernel/portable/src/fat16.c -o $(K32_BUILD)/v2-host
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(K32_BUILD)/v2-host --usb-mount-identity
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_native32_v2_files.rb $(K32_BUILD)/v2-host --require-yjit
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_native32_v2_files.rb $(K32_BUILD)/v2-host
	UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_native32_v2_memory.rb $(K32_BUILD)/v2-host --require-yjit
	UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_native32_v2_memory.rb $(K32_BUILD)/v2-host
	UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_native32_v2_stat.rb $(K32_BUILD)/v2-host --require-yjit
	UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_native32_v2_stat.rb $(K32_BUILD)/v2-host
	UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_native32_v2_times.rb $(K32_BUILD)/v2-host --require-yjit
	UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_native32_v2_times.rb $(K32_BUILD)/v2-host
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_native32_v2_dir.rb $(K32_BUILD)/v2-host --require-yjit
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_native32_v2_dir.rb $(K32_BUILD)/v2-host
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_native32_v2_volume.rb $(K32_BUILD)/v2-host --require-yjit
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_native32_v2_volume.rb $(K32_BUILD)/v2-host
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_native32_v2_version.rb $(K32_BUILD)/v2-host --require-yjit
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_native32_v2_version.rb $(K32_BUILD)/v2-host
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_native32_v2_startup.rb $(K32_BUILD)/v2-host --require-yjit
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_native32_v2_startup.rb $(K32_BUILD)/v2-host
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --yjit tools/check_native32_v2_log.rb $(K32_BUILD)/v2-host --require-yjit
	ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ruby --disable-yjit tools/check_native32_v2_log.rb $(K32_BUILD)/v2-host
endif
