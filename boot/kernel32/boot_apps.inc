/* SPDX-License-Identifier: BSD-2-Clause */
/* K3AV in the Advanced partition describes the populated FAT16 prefix.
 * Leave the complete volume in the filesystem of the outer image. */
.set APP_META, 0x6200
.set APP_RAM, K32_ADMISSION_END
.set APP_HEADER_LBA, K32_FALLBACK_LBA + 32
/* Check the actual BIOS memory range before reading the prefix. */
.set APP_PREFIX_LIMIT, 640

load_boot_apps:
 movw $APP_META >> 4,%ax
 movw %ax,%es
 xorw %bx,%bx
 movw $APP_HEADER_LBA,%ax
 call app_read
 cmpl $0x5641334b,APP_META             /* K3AV */
 jne app_fail
 cmpl $4480,APP_META+8
 jne app_fail
 movl APP_META+4,%eax
 testl %eax,%eax
 jz app_fail
 cmpl $APP_PREFIX_LIMIT,%eax
 ja app_fail
 movw %ax,app_left
 shll $9,%eax
 addl $APP_RAM,%eax
 movl %eax,apps_end
 pushw %ds
 int $0x12
 popw %ds
 movzwl %ax,%eax
 shll $10,%eax
 cmpl apps_end,%eax
 jb app_fail
 movzwl 0x40e,%eax
 testl %eax,%eax
 jz app_map
 shll $4,%eax
 cmpl apps_end,%eax
 jb app_fail

app_map:
 movw $0x5020,%di
 movw 0x500c,%cx
app_range:
 cmpl $0,4(%di)
 jne app_next
 movl (%di),%eax
 cmpl apps_end,%eax
 jae app_next
 movl 12(%di),%edx
 addl 8(%di),%eax
 adcl $0,%edx
 testl %edx,%edx
 jnz app_intersection
 cmpl $APP_RAM,%eax
 jbe app_next
app_intersection:
 cmpl $1,16(%di)
 jne app_fail
 cmpl $APP_RAM,(%di)
 ja app_next
 testl %edx,%edx
 jnz app_covered
 cmpl apps_end,%eax
 jb app_next
app_covered:
 movb $1,app_coverage
app_next:
 addw $24,%di
 loop app_range
 cmpb $1,app_coverage
 jne app_fail

 movw $APP_RAM >> 4,%ax
 movw %ax,%es
 xorw %bx,%bx
app_sector:
 movw app_lba,%ax
 call app_read
 addw $512,%bx
 jnc app_advance
 movw %es,%ax
 addw $0x1000,%ax
 movw %ax,%es
app_advance:
 incw app_lba
 decw app_left
 jnz app_sector
 ret

app_read:
 .ifdef K32_PARTITION
 bios_partition_chs BIOS_ADVANCED_EXTENT, app_fail
 .else
 /* The standalone floppy has 18 sectors per track and two heads. */
 pushw %bx
 xorw %dx,%dx
 movw $18,%bx
 divw %bx
 popw %bx
 movb %dl,%cl
 incb %cl
 movb %al,%dh
 andb $1,%dh
 shrw $1,%ax
 movb %al,%ch
 movb drive,%dl
 .endif
 pushw %ds
 pushw %es
 pushw %bx
 movw $0x0201,%ax
 int $0x13
 popw %bx
 popw %es
 popw %ds
 jc app_fail
 ret

app_fail:
 movw $app_message,%si
 jmp print_failure

app_message: .asciz "K32 BIOS APP VOLUME REJECT\n"
app_lba: .word APP_HEADER_LBA+1
app_left: .word 0
kernel_sectors: .word K32_LOAD_SECTORS
admission_end: .long K32_ADMISSION_END
apps_end: .long 0
app_profile: .byte 1
app_coverage: .byte 0
