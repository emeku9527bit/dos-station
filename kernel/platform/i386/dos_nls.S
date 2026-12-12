/* SPDX-License-Identifier: BSD-2-Clause */
/* DOS-003/007: copied into the read-only VM86 CP437 page. The guest
   calls this routine with a far CALL. Only AL changes on return. */
.section .rodata.vm86_nls,"a",@progbits
.code16
.arch i8086
.global k32_dos_country_case
k32_dos_country_case:
    pushw %bx
    movb %al, %bl
    movb $0, %bh
    movb %cs:0x104(%bx), %al  /* dos_nls_tables.collate */
    popw %bx
    lret
.if . - k32_dos_country_case != 12
    .error "unexpected VM86 country callback size"
.endif
.section .note.GNU-stack,"",@progbits
