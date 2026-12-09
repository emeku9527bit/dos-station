/* SPDX-License-Identifier: BSD-2-Clause */
#include "user32.h"
.section .rodata.k32_user_fixture,"a",@progbits
.code32
.globl k32_app_start, k32_app_end, k32_app_spin, k32_app_spin_end
k32_app_start:
    movl $K32_USER_ARG,%ebx
    movl $0x1666,%esi
    movl $0x2777,%edi
    movl $0x3888,%ebp
    std
    stc
    movl $K32_USER_PING,%eax
    int $K32_USER_GATE
    pushfl
    popl %ecx
    cld
    andl $0x601,%ecx
    cmpl $0x601,%ecx
    jne bad
    cmpl $(K32_USER_ARG ^ K32_USER_COOKIE),%eax
    jne bad
    pushl %edx
again:
    movl $0x40000,%ecx
k32_app_spin:
    loop k32_app_spin
k32_app_spin_end:
    movl $K32_USER_PING,%eax
    int $K32_USER_GATE
    cmpl (%esp),%edx
    je again
    addl $4,%esp
    cmpl $K32_USER_TOP,%esp
    jne bad
    cmpl $(K32_USER_ARG ^ K32_USER_COOKIE),%eax
    jne bad
    cmpl $K32_USER_ARG,%ebx
    jne bad
    cmpl $0x1666,%esi
    jne bad
    cmpl $0x2777,%edi
    jne bad
    cmpl $0x3888,%ebp
    jne bad
    movw %cs,%ax
    cmpw $K32_USER_CS,%ax
    jne bad
    movw %ss,%ax
    cmpw $K32_USER_DS,%ax
    jne bad
    movw %ds,%ax
    cmpw $K32_USER_DS,%ax
    jne bad
    movw %es,%ax
    cmpw $K32_USER_DS,%ax
    jne bad
    movw %fs,%ax
    cmpw $K32_USER_DS,%ax
    jne bad
    movw %gs,%ax
    cmpw $K32_USER_DS,%ax
    jne bad
    cmpl $0,K32_USER_DATA+8
    jne bad
    movl $0xfacecafe,K32_USER_DATA+8
    cmpl $0xfacecafe,K32_USER_DATA+8
    jne bad
    movl $0x7fffffff,%eax
    int $K32_USER_GATE
    cmpl $-38,%eax
    jne bad
    movl $K32_USER_RESULT,%ebx
    jmp exit
bad:
    movl $0xbad,%ebx
exit:
    movl $K32_USER_EXIT,%eax
    int $K32_USER_GATE
.global k32_after_exit
k32_after_exit:
    jmp .
.globl k32_app_read, k32_fault_read, k32_app_write, k32_fault_write
k32_app_read:
    movl K32_USER_DATA,%eax
k32_fault_read:
    movl (%eax),%edx
    jmp bad
k32_app_write:
    movl K32_USER_DATA,%eax
k32_fault_write:
    movl $0x11223344,(%eax)
    jmp bad
.globl k32_fault_ro, k32_app_alias, k32_fault_alias
k32_fault_ro:
    movl $0x11223344,K32_USER_CODE
    jmp bad
k32_app_alias:
    movl K32_USER_DATA+4,%eax
k32_fault_alias:
    movl (%eax),%edx
    jmp bad
.globl k32_fault_guard, k32_fault_cli, k32_app_out, k32_fault_out
k32_fault_guard:
    movl K32_USER_GUARD,%eax
    jmp bad
k32_fault_cli:
    cli
    jmp bad
k32_app_out:
    movb $0x40,%al
k32_fault_out:
    outb %al,$0xe9
    jmp bad
.globl k32_fault_gate, k32_app_div, k32_fault_div
k32_fault_gate:
    int $K32_USER_CLOSED_GATE
    jmp bad
k32_app_div:
    xorl %edx,%edx
    xorl %ecx,%ecx
    movl $1,%eax
k32_fault_div:
    divl %ecx
    jmp bad
k32_app_end:
.section .note.GNU-stack,"",@progbits
