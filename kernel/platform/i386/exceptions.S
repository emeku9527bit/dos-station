/* SPDX-License-Identifier: BSD-2-Clause */
#include "exception_frame.h"
#ifdef K32_USER
#include "user32.h"
#endif
#ifdef K32_ELF32
#include <bsd/abi32.h>
#endif
.code32
.text
.globl k32_install_idt
k32_install_idt:
    movl $k32_idt, %edx
    movl $k32_vectors, %eax
    movl $K32_VECTOR_COUNT, %ecx
1:  movw %ax, (%edx)
    movl $(K32_CODE_SELECTOR | (K32_GATE_ATTRIBUTES << 24)), 2(%edx)
    roll $16, %eax
    movw %ax, 6(%edx)
    roll $16, %eax
    addl $16, %eax
    addl $K32_GATE_BYTES, %edx
    decl %ecx
    jnz 1b
#ifdef K32_USER
    movb $0xee,k32_idt+K32_USER_GATE*K32_GATE_BYTES+5
#endif
#ifdef K32_ELF32
    movb $0xee,k32_idt+BSD32_GATE*K32_GATE_BYTES+5
#endif
    lidt k32_idtr
    ret

/* Intel486 error-code vectors. Other slots use the no-error fatal path
 * (except a breakpoint at the explicitly permitted acceptance sites). */
.balign 16
.globl k32_vectors, k32_vectors_end
k32_vectors:
.set vector, 0
.rept K32_VECTOR_COUNT
    .if vector != 8 && vector != 10 && vector != 11 && vector != 12 && vector != 13 && vector != 14 && vector != 17
        pushl $0
    .endif
    pushl $vector
    jmp k32_exception_entry
    .balign 16
    .set vector, vector+1
.endr
k32_vectors_end:

k32_exception_entry:
    pushal
#ifdef K32_PAGING
    xorl %edx,%edx
    cmpl $14,K32_VECTOR-16(%esp)
    jne 2f
    movl %cr2,%edx
2:
#endif
    xorl %eax, %eax
    movw %ds, %ax
    pushl %eax
    movw %es, %ax
    pushl %eax
    movw %fs, %ax
    pushl %eax
    movw %gs, %ax
    pushl %eax
    /* SS uses the flat kernel selector. Segment overrides avoid depending
     * on an interrupted DS while acquiring the recursion guard. */
    movb $1,%al
    xchgb %al,%ss:k32_exception_busy
    testb %al,%al
    jnz k32_exception_stop
    movw $16, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    cld
    movl %esp, %ebx
    andl $-16, %esp
#ifdef K32_PAGING
    subl $8,%esp
    pushl %edx
#else
    subl $12,%esp
#endif
    pushl %ebx
    call k32_exception_dispatch
#ifdef K32_USER
    cmpl $2,%eax
    je k32_leave_user
#endif
    testl %eax, %eax
    jz k32_exception_stop
    movl %ebx, %esp
#if defined(K32_PROCESSES) || defined(K32_VM86)
.globl k32_restore_frame
k32_restore_frame:
#endif
    popl %eax
    movw %ax,%gs
    popl %eax
    movw %ax,%fs
    popl %eax
    movw %ax,%es
    popl %eax
    movw %ax,%ds
    movb $0,%ss:k32_exception_busy
    popal
    addl $8,%esp
    iret

.globl k32_exception_stop, k32_exception_halted
k32_exception_stop:
    cli
    hlt
k32_exception_halted:
    jmp k32_exception_stop

.section .rodata
k32_idtr:
    .word K32_VECTOR_COUNT*K32_GATE_BYTES-1
    .long k32_idt
.section .data.k32_early,"aw"
.balign 16
.globl k32_idt, k32_idt_end, k32_exception_busy
k32_idt:
    .zero K32_VECTOR_COUNT*K32_GATE_BYTES
k32_idt_end:
k32_exception_busy:
    .byte 0
.section .note.GNU-stack,"",@progbits
