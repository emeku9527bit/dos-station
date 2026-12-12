# SPDX-License-Identifier: BSD-2-Clause
K32_FALLBACK := $(BUILD)/kernel32-e820
K32_SECTORS := 352
K32_MEMORY_END := 0x4f000

K32_CFLAGS := $(COMMON_CFLAGS) $(SOFT_FLOAT) -std=c11 -fno-pie -fno-pic \
	-ffunction-sections -fdata-sections -Ikernel/portable/include -Ikernel/core/src
K32_E820_FLAGS := -DK32_E820 -DK32_EXCEPTION_TEST=0
K32_RELEASE_FLAGS := $(K32_E820_FLAGS) -DK32_PIT -DK32_PMM -DK32_PMM_TEST=0 \
	-DK32_PAGING -DK32_PAGING_TEST=0 -DK32_USER -DK32_ELF32 -DK32_DISK -DK32_SHELL \
	-DK32_FAT16_JOURNAL -DK32_VBE -DK32_PROCESSES -DK32_VM86 -DK32_DOS16 -DK32_RELEASE_MEDIA \
	-Isdk/native32/include -I$(SDK_BUILD)

K32_CONSUMER_SRC := kernel/core/src/shared_consumer.c \
	$(addprefix kernel/platform/i386/,consumer.c boot_info.c exceptions.c) \
	$(addprefix kernel/portable/src/,memory.c services.c diagnostics.c) \
	$(addprefix third_party/picolibc/string/,memset.c strlen.c)
K32_RELEASE_SRC := $(K32_CONSUMER_SRC) third_party/tinf/tinflate.c kernel/platform/x86/ahci.c kernel/platform/x86/text_console.c \
	$(addprefix kernel/platform/i386/,pit.c pmm_boot.c pmm_plan.c vm32.c paging_boot.c \
		user_boot.c user_protocol.c fpu.c native32.c ahci.c ac97.c mmio.c launch.c shell.c \
		shell_parse.c shell_serial.c console.c ps2_keyboard.c vbe.c dos16.c dos_mz.c elftrust.c) \
	$(addprefix kernel/portable/src/,image.c dynamic_image.c block.c dos_mcb.c fat16.c framebuffer.c sha256.c) \
	kernel/portable/native32/startup.c sdk/native32/libc/udiv64.c \
	$(addprefix third_party/picolibc/string/,memcpy.c memmove.c memcmp.c strcmp.c strcpy.c)
K32_ENTRY_SRC := $(addprefix kernel/platform/i386/,consumer_entry.S exception_entry.S)
K32_RELEASE_ASM := $(K32_ENTRY_SRC) $(addprefix kernel/platform/i386/,user_entry.S user_fixture.S dos_nls.S)
K32_RELEASE_OBJECTS := $(addprefix $(K32_BUILD)/,$(K32_RELEASE_SRC:.c=.o) $(K32_RELEASE_ASM:.S=.o))
K32_FALLBACK_OBJECTS := $(addprefix $(K32_FALLBACK)/,$(K32_CONSUMER_SRC:.c=.o) $(K32_ENTRY_SRC:.S=.o))

$(K32_BUILD)/third_party/tinf/tinflate.o: K32_CFLAGS += -DNDEBUG -Wno-sign-compare
$(K32_BUILD)/kernel/platform/i386/dos16.o $(K32_BUILD)/kernel/portable/src/fat16.o: K32_CFLAGS += -Oz

$(K32_BUILD)/%.o: %.c Makefile mk/kernel32.mk $(SDK_BUILD)/bsd32-v2-wire.h $(SDK_BUILD)/bsd32-syscalls.h
	@mkdir -p "$(@D)"
	$(CC) $(K32_CFLAGS) $(K32_RELEASE_FLAGS) -MMD -MP -c "$<" -o "$@"

$(K32_FALLBACK)/%.o: %.c Makefile mk/kernel32.mk
	@mkdir -p "$(@D)"
	$(CC) $(K32_CFLAGS) $(K32_E820_FLAGS) -MMD -MP -c "$<" -o "$@"

$(K32_BUILD)/kernel/platform/i386/consumer_entry.o $(K32_FALLBACK)/kernel/platform/i386/consumer_entry.o: kernel/platform/i386/consumer_entry.S mk/kernel32.mk
	@mkdir -p "$(@D)"
	$(AS) --32 --defsym K32_E820=1 --defsym K32_EXCEPTION_TEST=0 "$<" -o "$@"

$(K32_BUILD)/kernel/platform/i386/exception_entry.o: kernel/platform/i386/exceptions.S mk/kernel32.mk $(SDK_BUILD)/bsd32-syscalls.h
	@mkdir -p "$(@D)"
	$(CC) -m32 -march=i386 $(K32_RELEASE_FLAGS) -MMD -MP -c "$<" -o "$@"

$(K32_FALLBACK)/kernel/platform/i386/exception_entry.o: kernel/platform/i386/exceptions.S mk/kernel32.mk
	@mkdir -p "$(@D)"
	$(CC) -m32 -march=i386 $(K32_E820_FLAGS) -MMD -MP -c "$<" -o "$@"

$(K32_BUILD)/%.o: %.S mk/kernel32.mk $(SDK_BUILD)/bsd32-syscalls.h
	@mkdir -p "$(@D)"
	$(CC) -m32 -march=i386 $(K32_RELEASE_FLAGS) -MMD -MP -c "$<" -o "$@"

$(K32_FALLBACK)/%.o: %.S mk/kernel32.mk
	@mkdir -p "$(@D)"
	$(CC) -m32 -march=i386 $(K32_E820_FLAGS) -MMD -MP -c "$<" -o "$@"

$(K32_BUILD)/kernel/platform/i386/native32.o: $(SDK_BUILD)/bsd32-system-version.h
$(K32_BUILD)/kernel/platform/i386/elftrust.o: $(SDK_BUILD)/elftrust-default.h

K32_LDFLAGS := -m elf_i386 --gc-sections -z noexecstack -T kernel/core/consumer.ld -nostdlib

$(K32_BUILD)/kernel.elf: $(K32_RELEASE_OBJECTS) kernel/core/consumer.ld mk/kernel32.mk
	$(LD) $(K32_LDFLAGS) --defsym __kernel_load_sectors=$(K32_SECTORS) \
		--defsym __bios_admission_end=$(K32_MEMORY_END) -Map="$(@:.elf=.map)" -o "$@" $(filter %.o,$^)

$(K32_FALLBACK)/kernel.elf: $(K32_FALLBACK_OBJECTS) kernel/core/consumer.ld mk/kernel32.mk
	$(LD) $(K32_LDFLAGS) -Map="$(@:.elf=.map)" -o "$@" $(filter %.o,$^)

$(K32_BUILD)/kernel.bin $(K32_FALLBACK)/kernel.bin: %.bin: %.elf
	$(OBJCOPY) -O binary "$<" "$@"

-include $(K32_RELEASE_OBJECTS:.o=.d) $(K32_FALLBACK_OBJECTS:.o=.d)
