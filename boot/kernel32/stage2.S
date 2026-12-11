/* SPDX-License-Identifier: BSD-2-Clause */
.code16
.arch i386
.global _start
.ifdef K32_PARTITION
.include "boot/bios_chs.inc"
.set K32_RELATIVE_IO, 1
.endif
.ifdef K32_RELEASE_MEDIA
.set K32_RELATIVE_IO, 1
.endif
.ifndef K32_LOAD_SECTORS
.set K32_LOAD_SECTORS, 32
.endif
.ifndef K32_ADMISSION_END
.set K32_ADMISSION_END, 0x34000
.endif
/* Transfers stay below the stack in the admitted E820 interval.
 * Every BIOS request fits inside one aligned DMA segment. */
.if K32_LOAD_SECTORS != 32 && K32_LOAD_SECTORS != 37 && K32_LOAD_SECTORS != 44 && K32_LOAD_SECTORS != 52 && K32_LOAD_SECTORS != 128 && K32_LOAD_SECTORS != 160 && K32_LOAD_SECTORS != 192 && K32_LOAD_SECTORS != 224 && K32_LOAD_SECTORS != 256 && K32_LOAD_SECTORS != 288 && K32_LOAD_SECTORS != 352
.error "unsupported K32 stage2 sector count"
.endif
.if K32_LOAD_SECTORS == 352
.set K32_PROFILE_END, 0x4f000
.elseif K32_LOAD_SECTORS >= 192
.set K32_PROFILE_END, 0x44000
.else
.set K32_PROFILE_END, 0x34000
.endif
.if K32_ADMISSION_END != K32_PROFILE_END
.error "stage2 E820 interval differs from loader profile"
.endif
.set K32_LOAD_END, 0x10000 + K32_LOAD_SECTORS * 512
.set K32_STACK_BASE, K32_ADMISSION_END - 0x4000
.if K32_LOAD_END > K32_STACK_BASE
.error "K32 disk read outside the validated destination"
.endif
.ifdef K32_RELEASE_MEDIA
/* Keep the fallback at LBA 320 or the next aligned block after the kernel.
 * The release image builder uses the same layout. */
.set K32_FALLBACK_LBA, (9 + K32_LOAD_SECTORS + 31) & ~31
.if K32_FALLBACK_LBA < 320
.set K32_FALLBACK_LBA, 320
.endif
.endif
_start:
 movb %dl, drive
.ifdef K32_RELEASE_MEDIA
 /* The shell's paging path needs a 486. Keep the original 386 kernel. */
 pushfl
 popl %ecx
 movl %ecx,%eax
 xorl $0x40000,%eax
 pushl %eax
 popfl
 pushfl
 popl %eax
 pushl %ecx
 popfl
 xorl %ecx,%eax
 testl $0x40000,%eax
 jnz 1f
 movw $K32_FALLBACK_LBA,relative_lba
 movw $32,kernel_sectors
 movl $0x34000,admission_end
 movb $0,app_profile
1:
.endif
 xorw %ax,%ax
 movw %ax,%es
 movw $0x5000,%di
 movw $800,%cx
 rep stosw
 movl $0x3242494b,0x5000
 movl $1,0x5004
 movl $1568,0x5008
 movl $24,0x5010
 movl $1,0x5014
 xorl %ebx,%ebx
 movw $0x5020,%di
next:
 incl calls
 cmpl $128,calls
 ja fail
 cmpl $64,0x500c
 jae fail
 movl $1,20(%di)
 movl $0xe820,%eax
 movl $0x534d4150,%edx
 movl $24,%ecx
 int $0x15
 jc fail
 cmpl $0x534d4150,%eax
 jne fail
 cmpl $20,%ecx
 je short_record
 cmpl $24,%ecx
 jne fail
 testl $1,20(%di)
 jz skip
 jmp validate
short_record:
 movl $1,20(%di)
validate:
.ifdef TEST_SHORT_STACK
 /* Restrict the BIOS conventional usable descriptor to one page short. */
 cmpl $0,(%di)
 jne 2f
 cmpl $0,4(%di)
 jne 2f
 cmpl $1,16(%di)
 jne 2f
 movl $K32_ADMISSION_END - 0x1000,8(%di)
 movl $0,12(%di)
2:
.endif
 movl 8(%di),%eax
 orl 12(%di),%eax
 jz fail
 movl (%di),%eax
 movl 4(%di),%edx
 addl 8(%di),%eax
 adcl 12(%di),%edx
 jc fail
 /* Any nonusable intersection with the mandatory interval rejects. */
 cmpl $0,4(%di)
 jne accept
reserved_limit:
.ifdef K32_RELEASE_MEDIA
 movl admission_end,%esi
 cmpl %esi,(%di)
.else
 cmpl $K32_ADMISSION_END,(%di)
.endif
 jae accept
 testl %edx,%edx
 jnz intersects
 cmpl $0x5000,%eax
 jbe accept
intersects:
 cmpl $1,16(%di)
 jne fail
 /* A single usable range must cover the entire mandatory interval. */
 cmpl $0x5000,(%di)
 ja accept
 testl %edx,%edx
 jnz covered
usable_limit:
.ifdef K32_RELEASE_MEDIA
 cmpl admission_end,%eax
.else
 cmpl $K32_ADMISSION_END,%eax
.endif
 jb accept
covered:
 movb $1,coverage
accept:
 incl 0x500c
 addw $24,%di
skip:
 testl %ebx,%ebx
 jz complete
 cmpl %ebx,previous
 je fail
 movl %ebx,previous
 jmp next
complete:
 cmpb $1,coverage
 jne fail
 movl $1,0x5018
 movl calls,%eax
 movl %eax,0x501c
 /* All kernel destination/stack/BSS intervals validated before disk write. */
 movw $0x1000,%ax
 movw %ax,%es
 xorw %bx,%bx
 .ifndef K32_RELATIVE_IO
 movb $10,sector
 movb $0,head
 .endif
kernel_read_count:
.ifdef K32_RELEASE_MEDIA
 movw kernel_sectors,%ax
 movw %ax,left
.else
 movw $K32_LOAD_SECTORS,left
.endif
read:
 .ifdef K32_RELEASE_MEDIA
 movw relative_lba,%ax
 call app_read
 .else
 .ifdef K32_PARTITION
 movw relative_lba,%ax
 bios_partition_chs BIOS_ADVANCED_EXTENT, disk_fail
 movw $0x0201,%ax
 .else
 movb $2,%ah
 movb $1,%al
 movb cylinder,%ch
 movb sector,%cl
 movb head,%dh
 movb drive,%dl
 .endif
 .ifdef TEST_DISK_ERROR
 cmpw $1,left
 jne 2f
 xorb %cl,%cl
2:
 .endif
 .ifdef TEST_BOUNDARY
 /* Separate debug port records the actual BIOS input registers. */
 pushw %ax
 movb %cl,%al
 outb %al,$0xea
 movb %ch,%al
 outb %al,$0xea
 movb %dh,%al
 outb %al,$0xea
 movw %es,%ax
 outb %al,$0xea
 movb %ah,%al
 outb %al,$0xea
 movb %bl,%al
 outb %al,$0xea
 movb %bh,%al
 outb %al,$0xea
 popw %ax
 pushw %ax
 outb %al,$0xea
 movb %ah,%al
 outb %al,$0xea
 popw %ax
 .endif
 int $0x13
 jc disk_fail
 .endif
 addw $512,%bx
 .if K32_LOAD_SECTORS > 128
 jnc 3f
 /* Carry advances the segment by 64 KiB before the next read. */
 movw %es,%ax
 addw $0x1000,%ax
 movw %ax,%es
3:
 .endif
 .ifdef K32_RELATIVE_IO
 incw relative_lba
 .else
 incb sector
 cmpb $19,sector
 jb pos
 movb $1,sector
 xorb $1,head
 jnz pos
 /* Reads from sector 10 cross the cylinder boundary. */
 incb cylinder
pos:
 movb cylinder,%ch
 .endif
 decw left
 jnz read
.ifdef K32_RELEASE_MEDIA
 cmpb $0,app_profile
 je enter_protected
.endif
.ifdef K32_VBE
 call vbe_setup
.endif
.ifdef K32_RELEASE_MEDIA
 call load_boot_apps
.endif
enter_protected:
 cli
 lgdt descriptor
 movl %cr0,%eax
 orl $1,%eax
 movl %eax,%cr0
 ljmpl $8,$protected
disk_fail:
 movw $disk_message,%si
 jmp print_failure
fail:
 movw $message,%si
print_failure:
1: lodsb
 testb %al,%al
 jz halt
 outb %al,$0xe9
 jmp 1b
halt: cli
 hlt
 jmp halt

.ifdef K32_VBE
/* Optional VBE handoff within the admitted and identity-mapped E820 page.
 * Keep the controller buffer separate: firmware may put its mode list there. */
.set VBE_CONTROLLER, 0x5800
.set VBE_HANDOFF, 0x5a00
.set VBE_MODE_INFO, VBE_HANDOFF + 16
vbe_setup:
 xorl %eax,%eax
 movw %ax,%es
 cld
 movw $VBE_CONTROLLER,%di
 movw $392,%cx                     /* 512 + 16 + 256 bytes */
 rep stosw
 cmpl $0,0x40                     /* No INT 10h vector */
 je vbe_done
 movl $0x32454256,VBE_CONTROLLER   /* "VBE2" requests the extended block */
 movw $VBE_CONTROLLER,%di
 movw $0x4f00,%ax
 call vbe_call
 cmpw $0x004f,%ax
 jne vbe_done
 cmpl $0x41534556,VBE_CONTROLLER   /* "VESA" */
 jne vbe_done
 cmpw $0x0200,VBE_CONTROLLER+4
 jb vbe_done
 movzwl VBE_CONTROLLER+16,%eax     /* VideoModePtr segment:offset */
 shll $4,%eax
 movzwl VBE_CONTROLLER+14,%edx
 addl %edx,%eax
 cmpl $0x500,%eax
 jb vbe_done
 movl %eax,vbe_cursor
 movw $256,vbe_left
vbe_next:
 decw vbe_left
 js vbe_done
 movl vbe_cursor,%eax
 cmpl $0xffffe,%eax
 ja vbe_done
 addl $2,vbe_cursor
 movw %ax,%di
 andw $15,%di
 shrl $4,%eax
 movw %ax,%es
 movw %es:(%di),%ax
 cmpw $0xffff,%ax
 je vbe_done
 cmpw $0x100,%ax
 jb vbe_next
 cmpw $0x1ff,%ax
 ja vbe_next
 movw %ax,vbe_mode

 xorw %ax,%ax
 movw %ax,%es
 movw $VBE_MODE_INFO,%di
 movw $128,%cx
 rep stosw
 movw $VBE_MODE_INFO,%di
 movw vbe_mode,%cx
 movw $0x4f01,%ax
 call vbe_call
 cmpw $0x004f,%ax
 jne vbe_next
 movb VBE_MODE_INFO,%al
 andb $0x99,%al                  /* Supported, color, graphics, linear */
 cmpb $0x99,%al
 jne vbe_next
 cmpl $0x01e00280,VBE_MODE_INFO+18 /* 640 x 480 */
 jne vbe_next
 cmpw $0x2001,VBE_MODE_INFO+24    /* One plane, 32 bits per pixel */
 jne vbe_next
 cmpb $6,VBE_MODE_INFO+27        /* Direct Color */
 jne vbe_next
 cmpl $0,VBE_MODE_INFO+40
 je vbe_next
 movw vbe_mode,%bx
 orw $0x4000,%bx                 /* Flat frame buffer, default refresh */
 movw $0x4f02,%ax
 call vbe_call
 cmpw $0x004f,%ax
 jne vbe_next
 movl $0x01100001,VBE_HANDOFF+4    /* version 1, 272 bytes */
 movw VBE_CONTROLLER+4,%ax
 movw %ax,VBE_HANDOFF+8
 movw VBE_CONTROLLER+18,%ax
 movw %ax,VBE_HANDOFF+10
 movw vbe_mode,%ax
 movw %ax,VBE_HANDOFF+12
 movl $0x5632334b,VBE_HANDOFF      /* "K32V" commits the record */
vbe_done:
 ret
vbe_call:
 pushw %ds
 pushw %es
 int $0x10
 popw %es
 popw %ds
 cld
 ret
vbe_cursor: .long 0
vbe_left: .word 0
vbe_mode: .word 0
.endif

.ifdef K32_RELEASE_MEDIA
.include "boot/kernel32/boot_apps.inc"
.endif

.align 8
gdt: .quad 0,0x00cf9a000000ffff,0x00cf92000000ffff
descriptor: .word 23
 .long gdt
disk_message: .asciz "K32 BIOS DISK REJECT\n"
message: .asciz "K32 BIOS MAP REJECT\n"
drive: .byte 0
.ifdef K32_RELATIVE_IO
relative_lba: .word 9
.else
sector: .byte 10
head: .byte 0
cylinder: .byte 0
.endif
left: .word 32
coverage: .byte 0
calls: .long 0
previous: .long 0
.code32
protected:
 movw $16,%ax
 movw %ax,%ds
 movw %ax,%es
 movw %ax,%ss
 movw %ax,%fs
 movw %ax,%gs
.ifdef TEST_BAD_INFO
 movl $2,0x5004
.endif
 .ifdef TEST_BOUNDARY
 /* Dirty the test image's NOLOAD span only after E820 and disk success. */
 .set poison_dwords, (K32_STACK_BASE-K32_LOAD_END) >> 2
 cld
 movl $K32_LOAD_END,%edi
 movl $poison_dwords,%ecx
 movl $0xa5a5a5a5,%eax
 rep stosl
 .endif
 movl $0x10000,%eax
 jmp *%eax
.section .note.GNU-stack,"",@progbits
