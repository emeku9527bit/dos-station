/* SPDX-License-Identifier: BSD-2-Clause */
OUTPUT_FORMAT(elf32-i386)
ENTRY(_start)
PHDRS {
    text PT_LOAD FILEHDR PHDRS FLAGS(5);
    data PT_LOAD FLAGS(6);
    stack PT_GNU_STACK FLAGS(6);
}
SECTIONS {
    . = 0xe0240000 + SIZEOF_HEADERS;
    .text : { *(.text.start) *(.text*) *(.rodata*) } :text
    . = ALIGN(4096);
    /* Even a code-only application gets a valid writable LOAD. */
    .data : { BYTE(0); *(.data*) } :data
    .bss (NOLOAD) : { *(.bss*) *(COMMON) } :data
    .unsupported : {
        *(.tdata* .tbss* .preinit_array* .init_array* .fini_array* .ctors* .dtors* .init .init.* .fini .fini.*)
    } :data
    ASSERT(SIZEOF(.unsupported) == 0, "Native32 TLS and initializers are unsupported")
    /DISCARD/ : { *(.eh_frame*) *(.note*) *(.comment*) }
}
