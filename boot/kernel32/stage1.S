/* i386 BIOS prototype, not the universal image. BOOT-002, CPU-002.
 * Keep the entry/error path valid on 8088; reject pre-386 CPUs before LGDT.
 */
.code16
.arch i8086
.section .text
.global _start
.ifdef K32_PARTITION
.include "boot/bios_chs.inc"
.endif
.ifndef K32_ADMISSION_END
.set K32_ADMISSION_END, 0x34000
.endif
.if K32_ADMISSION_END != 0x34000 && K32_ADMISSION_END != 0x44000
.error "unsupported Kernel32 BIOS memory interval"
.endif
.set K32_CONVENTIONAL_KIB, K32_ADMISSION_END >> 10
.set K32_EBDA_MIN, K32_ADMISSION_END >> 4
_start:
    cli
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $0x7c00, %sp
    cld
    movb %dl, boot_drive
    .include "boot/cpu_probe.inc"
    require_386 cpu_error
    .ifdef K32_PARTITION
    cmpw $0x0201, BIOS_BOOT_RECORD+8
    jne disk_error
    cmpb BIOS_BOOT_RECORD+10, %dl
    jne disk_error
    .endif
    int $0x12
.ifdef TEST_SHORT_MEMORY
.set TEST_MEMORY_REJECT, 1
    movw $K32_CONVENTIONAL_KIB - 1, %ax
.endif
conventional_limit:
    cmpw $K32_CONVENTIONAL_KIB, %ax
    jb memory_error
.ifdef TEST_LOW_EBDA
.set TEST_MEMORY_REJECT, 1
    movw $K32_EBDA_MIN - 1, 0x40e
.endif
ebda_limit:
    cmpw $K32_EBDA_MIN, 0x40e
    jae bootstrap_ok
    cmpw $0, 0x40e
    jne memory_error
bootstrap_ok:
    movw $0x0800, %ax
    movw %ax, %es
    xorw %bx, %bx
    .ifndef K32_PARTITION
    movb $2, cur_sector
    movb $0, cur_head
    movb $0, cur_cyl
    .endif
    movw $8, sectors_left
read_next:
    .ifdef K32_PARTITION
    movw relative_lba, %ax
    bios_partition_chs BIOS_ADVANCED_EXTENT, disk_error
    movw $0x0201, %ax
    .else
    movb $2, %ah  /* BIOS INT 13h AH=02: READ, not AH=03 WRITE */
    movb $1, %al
    movb cur_cyl, %ch
    movb cur_sector, %cl
    movb cur_head, %dh
    movb boot_drive, %dl
    .endif
    int $0x13
    jc disk_error
    addw $512, %bx
    jnc no_segment_carry
    movw %es, %ax
    addw $0x1000, %ax
    movw %ax, %es
no_segment_carry:
    .ifdef K32_PARTITION
    incw relative_lba
    .else
    incb cur_sector
    cmpb $19, cur_sector
    jb sector_ok
    movb $1, cur_sector
    xorb $1, cur_head
    jnz sector_ok
    incb cur_cyl
sector_ok:
    .endif
    decw sectors_left
    jnz read_next
    .ifdef K32_PARTITION
    movb boot_drive, %dl
    .endif
    ljmp $0, $0x8000
disk_error:
.arch i8086
    movw $disk_message, %si
    jmp print_error
memory_error:
    movw $memory_message, %si
    jmp print_error
cpu_error:
    pushw %di
    popf
    movw $cpu_message, %si
print_error:
    cld
    lodsb
    testb %al, %al
    jz halt16
.ifdef TEST_MEMORY_REJECT
    outb %al, $0xe9
.endif
    movb $0x0e, %ah
    movw $0x0007, %bx
    int $0x10
    jmp print_error
halt16:
    cli
    hlt
    jmp halt16
.align 8
gdt:
    .quad 0
    .quad 0x00cf9a000000ffff
    .quad 0x00cf92000000ffff
gdt_end:
gdt_desc:
    .word gdt_end-gdt-1
    .long gdt
boot_drive: .byte 0
.ifdef K32_PARTITION
relative_lba: .word 1
.else
cur_sector: .byte 2
cur_head: .byte 0
cur_cyl: .byte 0
.endif
sectors_left: .word 32
cpu_message: .asciz "elf-dos: this prototype requires 386+"
disk_message: .asciz "elf-dos: disk read error"
memory_message: .asciz "elf-dos: insufficient BIOS low memory"
.org 510
.word 0xaa55
