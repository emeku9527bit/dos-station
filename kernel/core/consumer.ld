/* SPDX-License-Identifier: BSD-2-Clause */
ENTRY(_kernel_entry)
PROVIDE(__kernel_load_sectors = 32);
__profile_end = __kernel_load_sectors == 352 ? 0x4f000 :
                __kernel_load_sectors >= 192 ? 0x44000 : 0x34000;
PROVIDE(__bios_admission_end = __profile_end);
PHDRS { code PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); }
SECTIONS {
  . = 0x10000;
  __kernel_start = .;
  __kernel_load_end = __kernel_start + 512 * __kernel_load_sectors;
  .text : { KEEP(*(.text.entry)) *(.text*) } :code
  .rodata : { *(.rodata*) } :code
  .data : { *(.data*) KEEP(*(.k32_load_tail)) } :data
  __data_end = .;
  .k32_boundary (__kernel_load_end - 512) : {
    KEEP(*(.k32_boundary))
  } :data
  ASSERT(SIZEOF(.k32_boundary) == 0 ||
         (__kernel_load_sectors >= 128 && SIZEOF(.k32_boundary) == 512 &&
          __data_end <= ADDR(.k32_boundary)), "Kernel32 boundary fixture overlaps data")
  __file_end = SIZEOF(.k32_boundary) ? ADDR(.k32_boundary) + SIZEOF(.k32_boundary) : __data_end;
  . = __file_end;
  /* This is also the stage2 CHS read envelope. BSS is cleared after entry. */
  ASSERT(__kernel_load_sectors == 32 || __kernel_load_sectors == 37 || __kernel_load_sectors == 44 || __kernel_load_sectors == 52 || __kernel_load_sectors == 128 || __kernel_load_sectors == 160 || __kernel_load_sectors == 192 || __kernel_load_sectors == 224 || __kernel_load_sectors == 256 || __kernel_load_sectors == 288 || __kernel_load_sectors == 352,
         "Kernel32 unknown loader profile")
  ASSERT(__bios_admission_end == __profile_end,
         "Kernel32 E820 admission differs from loader profile")
  ASSERT(__file_end <= __kernel_load_end,
         "Kernel32 file exceeds BIOS load window")
  ASSERT(__kernel_load_end <= __stack_base,
         "Kernel32 load window overlaps the stack")
  .bss ALIGN(16) (NOLOAD) : {
    __bss_start = .;
    *(COMMON) *(.bss*)
    . = ALIGN(16);
    __heap_start = .;
    . += 4096;
    __heap_end = .;
    __bss_end = .;
  } :data
  __resident_end = .;
  __stack_base = __kernel_load_sectors >= 128 ? __bios_admission_end - 0x4000 : 0x20000;
  ASSERT(__resident_end <= __stack_base, "Kernel32 resident memory overlaps stack")
  .stack __stack_base (NOLOAD) : {
    __stack_bottom = .;
    . += 0x4000;
    __stack_top = .;
  } :data
  ASSERT(__stack_top <= __bios_admission_end, "Kernel32 stack exceeds E820 admission")
  ASSERT((__stack_top & 15) == 0, "Kernel32 stack alignment")
  /DISCARD/ : { *(.comment*) *(.eh_frame*) *(.note*) }
}
