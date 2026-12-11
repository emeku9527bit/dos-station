/* SPDX-License-Identifier: BSD-2-Clause */
/* DOS-003/006/007: parent and EXEC children share redirected stdin. */
.code16
.arch i8086
.section .text
.global _start, code_end

.macro require condition
    \condition 1f
    jmp fail
1:
.endm

.macro read_expected byte
    movw $0x06c7, %ax
    movw $0x00ff, %dx
    stc
    int $0x21
    require jc
    require jnz
    cmpb \byte, %al
    require je
.endm

_start:
    cmpb $2, 0x80
    jne parent
    jmp child

parent:
    movw $0xff0, %sp
    pushw %ds
    popw %es
    movw $0x0100, %bx
    movw $0x4a00, %ax
    int $0x21
    require jnc

    movb $0xe1, stage
    movw $input_name, %dx
    movw $0x3d00, %ax
    int $0x21
    require jnc
    movw %ax, alias
    movw %ax, %bx
    xorw %cx, %cx
    movw $0x4600, %ax
    int $0x21
    require jnc
    movw %ds, params+4
    read_expected $'A'

    movb $0xe2, stage
    call exec_child
    read_expected $'C'
    movb $0xe3, stage
    movb $'D', child_tail+2
    call exec_child
    read_expected $'E'
    movw $0x0b00, %ax
    int $0x21
    cmpw $0x0b00, %ax
    require je

    movw alias, %bx
    xorw %cx, %cx
    xorw %dx, %dx
    movw $0x4201, %ax
    int $0x21
    require jnc
    cmpw $5, %ax
    require je
    testw %dx, %dx
    require jz
    movw $0x4c71, %ax
    int $0x21

exec_child:
    pushw %ds
    popw %es
    movw $child_name, %dx
    movw $params, %bx
    movw $0x4b00, %ax
    int $0x21
    require jnc
    movw $0x4d00, %ax
    int $0x21
    cmpw $0x0072, %ax
    require je
    ret

child:
    cmpb $0xff, 0x18
    require jne
    movw $0x0b00, %ax
    int $0x21
    cmpw $0x0bff, %ax
    require je
    read_expected 0x82
    cmpb $'D', %al
    jne exit_child
    xorw %bx, %bx
    movw $0x3e00, %ax
    int $0x21
    require jnc
exit_child:
    movw $0x4c72, %ax
    int $0x21

fail:
    movb stage, %al
    movb $0x4c, %ah
    int $0x21

code_end:
input_name: .asciz "STDCHAIN.BIN"
child_name: .asciz "STDCHILD.COM"
params: .word 0, child_tail, 0, 0, 0, 0, 0
child_tail: .byte 2, ' ', 'B', 13
alias: .word 0
stage: .byte 0xff
