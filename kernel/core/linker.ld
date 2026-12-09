ENTRY(_kernel_entry)
PHDRS {
  code PT_LOAD FLAGS(5);
  data PT_LOAD FLAGS(6);
}
SECTIONS {
  . = 0x10000;
  .text : { *(.text*) } :code
  .rodata : { *(.rodata*) } :code
  .data : { *(.data*) } :data
  .bss (NOLOAD) : {
    __bss_start = .;
    *(COMMON) *(.bss*)
    __bss_end = .;
  } :data
  __kernel_end = .;
  ASSERT(__kernel_end <= 0x14000, "Kernel memory exceeds 32-sector load window")
  /DISCARD/ : { *(.comment*) *(.eh_frame*) *(.note*) }
}

