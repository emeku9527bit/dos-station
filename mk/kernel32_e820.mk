# SPDX-License-Identifier: BSD-2-Clause
$(K32_BUILD)/stage1.o: boot/kernel32/stage1.S boot/cpu_probe.inc mk/kernel32_e820.mk
	@mkdir -p "$(@D)"
	$(AS) --32 --defsym K32_ADMISSION_END=0x34000 "$<" -o "$@"

$(K32_BUILD)/stage1.bin: $(K32_BUILD)/stage1.o
	$(LD) -m elf_i386 -Ttext 0x7c00 --oformat binary -e _start -o "$@" "$<"

$(K32_BUILD)/stage2.o: boot/kernel32/stage2.S boot/kernel32/boot_apps.inc mk/kernel32_e820.mk mk/kernel32.mk
	@mkdir -p "$(@D)"
	$(AS) --32 --defsym K32_LOAD_SECTORS=$(K32_SECTORS) --defsym K32_ADMISSION_END=$(K32_MEMORY_END) \
		--defsym K32_RELEASE_MEDIA=1 --defsym K32_VBE=1 "$<" -o "$@"

$(K32_BUILD)/stage2.bin: $(K32_BUILD)/stage2.o
	$(LD) -m elf_i386 -Ttext 0x8000 --oformat binary -e _start -o "$@" "$<"

$(K32_BUILD)/e820.img: $(K32_BUILD)/boot-apps32.img force-station-media
$(K32_BUILD)/test-e820.img: $(K32_BUILD)/test-apps32.img
$(K32_BUILD)/e820.img $(K32_BUILD)/test-e820.img: $(addprefix $(K32_BUILD)/,stage1.bin stage2.bin kernel.bin) \
		$(K32_FALLBACK)/kernel.bin tools/kernel32_image.py
	$(PYTHON) tools/kernel32_image.py build "$(K32_BUILD)" "$(K32_SECTORS)" \
		--applications "$(filter %.img,$^)" --fallback "$(K32_FALLBACK)/kernel.bin" --output "$@"
