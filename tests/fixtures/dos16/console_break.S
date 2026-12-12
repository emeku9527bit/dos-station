/* SPDX-License-Identifier: BSD-2-Clause */
/* DOS-002/003/007. A counted read interrupted by Ctrl+C and resumed
 * by IRET returns the complete line. Exit 70h identifies the original
 * regression where the echoed A was missing from the caller's buffer. */
.code16
.arch i8086
.section .text
.global _start, code_end
.macro require condition
    \condition 1f
    jmp fail
1:
.endm
.macro key value
    movw $\value, %cx
    movw $0x0500, %ax
    int $0x16
    testb %al, %al
    require jz
.endm
_start:
    movw $handler, %dx
    movw $0x2523, %ax
    int $0x21
    movw $device, %dx
    movw $0x3d02, %ax
    int $0x21
    require jnc
    movw %ax, handle
    movw $0x1900, %ax
    int $0x21
    cmpb $1, %al
    je serial
    key 0x1e41
    key 0x2e03
    key 0x3042
    key 0x1c0d
    jmp input
serial:
    movw $ready, %dx
    movw $0x0900, %ax
    int $0x21
input:
    movb $0xe2, stage
    movw handle, %bx
    movw $5, %cx
    movw $buffer, %dx
    movw $0x3f00, %ax
    int $0x21
.ifdef REBIND
    /* Classic16 refuses nested close while the editor owns the device.
     * If close and reopen succeeded, cancel the original request without
     * touching the buffer, then read only B CR LF on the new binding. */
    jnc retained
    cmpw $6, %ax
    require je
    cmpb $1, replaced
    require je
    cmpb $1, seen
    require je
    cmpw $0xcccc, buffer
    require je
    cmpw $0xcccc, buffer+2
    require je
    cmpb $0xcc, buffer+4
    require je
    movb $0xe6, stage
    movw handle, %bx
    movw $5, %cx
    movw $buffer, %dx
    movw $0x3f00, %ax
    int $0x21
    require jnc
    cmpw $3, %ax
    require je
    cmpw $0x0d42, buffer
    require je
    cmpw $0xcc0a, buffer+2
    require je
    movw $0x4c72, %ax
    int $0x21
retained:
    cmpb $0, replaced
    require je
    cmpw $1, close_error
    require je
.else
    require jnc
.endif
    movb $0xe3, stage
    cmpb $1, seen
    require je
    movb $0xe4, stage
    cmpw $4, %ax
    jne discarded
    cmpw $0x4241, buffer
    require je
    cmpw $0x0a0d, buffer+2
    require je
    cmpb $0xcc, buffer+4
    require je
    movw $0x4c71, %ax
    int $0x21
discarded:
    movb $0xe5, stage
    cmpw $3, %ax
    require je
    cmpw $0x0d42, buffer
    require je
    cmpw $0xcc0a, buffer+2
    require je
    movw $0x4c70, %ax
    int $0x21
handler:
    incb %cs:seen
.ifdef REBIND
    pushw %ax
    pushw %bx
    pushw %dx
    pushw %ds
    pushw %cs
    popw %ds
    movw handle, %bx
    movw $0x3e00, %ax
    int $0x21
    jnc reopen
    movw %ax, close_error
    jmp restored
reopen:
    movw $device, %dx
    movw $0x3d02, %ax
    int $0x21
    jc restored
    cmpw handle, %ax
    jne restored
    incb replaced
restored:
    popw %ds
    popw %dx
    popw %bx
    popw %ax
.endif
    iret
fail:
    movb stage, %al
    movb $0x4c, %ah
    int $0x21
code_end:
device: .asciz "CON"
ready: .ascii "BREAK READY\r\n$"
stage: .byte 0xe1
seen: .byte 0
handle: .word 0
buffer: .fill 5,1,0xcc
.ifdef REBIND
replaced: .byte 0
close_error: .word 0
.endif
