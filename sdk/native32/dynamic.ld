/* SPDX-License-Identifier: BSD-2-Clause */
OUTPUT_FORMAT(elf32-i386)
PHDRS {
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
    dynamic PT_DYNAMIC FLAGS(6);
    stack PT_GNU_STACK FLAGS(6);
}
SECTIONS {
    . = DEFINED(native_exec_base) ? native_exec_base : 0x1000;
    .text : { *(.text.start) *(.text*) *(.plt*) *(.rodata*) } :text
    .hash : { *(.hash) } :text
    .dynsym : { *(.dynsym) } :text
    .dynstr : { *(.dynstr) } :text
    .rel.plt : { *(.rel.plt) } :text
    .rel.dyn : { *(.rel.dyn) } :text
    . = ALIGN(4096);
    .dynamic : { *(.dynamic) } :data :dynamic
    .got : { *(.got) *(.got.plt) } :data
    .data : { PROVIDE_HIDDEN(__elfdos_gc_data_start = .); *(.data*) } :data
    .bss (NOLOAD) : { *(.bss*) *(COMMON) PROVIDE_HIDDEN(__elfdos_gc_data_end = .); } :data
    .unsupported : {
        *(.tdata* .tbss* .preinit_array* .init_array* .fini_array* .ctors* .dtors* .init .init.* .fini .fini.*)
    } :data
    ASSERT(SIZEOF(.unsupported) == 0, "Native32 TLS and initializers are unsupported")
    /DISCARD/ : { *(.comment*) *(.eh_frame*) *(.note*) }
}
