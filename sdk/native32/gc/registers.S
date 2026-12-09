/* SPDX-License-Identifier: BSD-2-Clause */
.text
.global GC_with_callee_saves_pushed
.hidden GC_with_callee_saves_pushed
.type GC_with_callee_saves_pushed,@function
GC_with_callee_saves_pushed:
    /* Keep i386 cdecl nonvolatile integer registers in the scanned stack. */
    movl 4(%esp), %eax
    movl 8(%esp), %ecx
    pushl %ebx
    pushl %ebp
    pushl %esi
    pushl %edi
    subl $4, %esp
    pushl $0
    pushl %ecx
    call *%eax
    addl $28, %esp
    ret
.size GC_with_callee_saves_pushed, .-GC_with_callee_saves_pushed
.section .note.GNU-stack,"",@progbits
