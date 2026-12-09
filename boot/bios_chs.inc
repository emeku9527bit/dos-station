/* SPDX-License-Identifier: BSD-2-Clause */
.equ BIOS_BOOT_RECORD, 0x0700
.equ BIOS_CLASSIC_EXTENT, BIOS_BOOT_RECORD+16
.equ BIOS_ADVANCED_EXTENT, BIOS_BOOT_RECORD+24
.equ BIOS_CHS_SECTORS, 0x0728
.equ BIOS_CHS_HEADS, 0x072a
.equ BIOS_CHS_LAST_CYLINDER, 0x072c

/* DS addresses low memory. Translate DX:AX into CX and DH for INT 13h. */
.macro bios_lba_chs failure
    cmpw BIOS_CHS_SECTORS, %dx
    jae \failure
    cmpw $0, BIOS_CHS_HEADS
    je \failure
    divw BIOS_CHS_SECTORS
    movw %dx, %cx
    incb %cl
    xorw %dx, %dx
    divw BIOS_CHS_HEADS
    cmpw BIOS_CHS_LAST_CYLINDER, %ax
    ja \failure
    movb %al, %ch
    rorb $1, %ah
    rorb $1, %ah
    orb %ah, %cl
    movb %dl, %dh
.endm

/* AX is a relative sector within an extent of at most 65535 sectors. */
.macro bios_partition_chs extent, failure
    pushw %ds
    pushw %bx
    xorw %bx, %bx
    movw %bx, %ds
    popw %bx
    cmpw \extent+4, %ax
    jae .Lpartition_failure\@
    addw \extent, %ax
    movw \extent+2, %dx
    adcw $0, %dx
    jc .Lpartition_failure\@
    bios_lba_chs .Lpartition_failure\@
    movb BIOS_BOOT_RECORD+10, %dl
    popw %ds
    jmp .Lpartition_done\@
.Lpartition_failure\@:
    popw %ds
    jmp \failure
.Lpartition_done\@:
.endm
