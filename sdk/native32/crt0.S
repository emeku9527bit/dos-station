/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/abi32.h>
#include <bsd/startup32.h>
#if defined(BSD32_C_MAIN) && defined(BSD32_LEGACY_STARTUP)
#error BSD32_C_MAIN requires the argument-bearing startup
#endif
.section .text.start,"ax",@progbits
.code32
.globl _start
_start:
    cld
    testl $(BSD32_STARTUP_ALIGNMENT - 1),%esp
    jnz 1f
    testl %eax,%eax
    jnz 1f
    testl %ebx,%ebx
    jnz 1f
    testl %ecx,%ecx
    jnz 1f
    testl %edx,%edx
    jnz 1f
    testl %esi,%esi
    jnz 1f
    testl %edi,%edi
    jnz 1f
    testl %ebp,%ebp
    jnz 1f
    pushfl
    popl %eax
    andl $BSD32_STARTUP_EFLAGS_CHECK_MASK,%eax
    cmpl $BSD32_STARTUP_ENTRY_EFLAGS,%eax
    jnz 1f
    movw %ds,%ax
    cmpw $0x23,%ax
    jne 1f
    movw %es,%ax
    cmpw $0x23,%ax
    jne 1f
    movw %fs,%ax
    cmpw $0x23,%ax
    jne 1f
    movw %gs,%ax
    cmpw $0x23,%ax
    jne 1f
    movw %ss,%ax
    cmpw $0x23,%ax
    jne 1f
    movw %cs,%ax
    cmpw $0x1b,%ax
    jne 1f
#ifndef BSD32_LEGACY_STARTUP
    movl BSD32_ARGC_OFFSET(%esp),%eax
    leal BSD32_ARGV_OFFSET(%esp),%edx
    subl $8,%esp
    pushl %edx
    pushl %eax
#endif
#ifdef BSD32_C_MAIN
    call main
#else
    call bsd32_main
#endif
#ifndef BSD32_LEGACY_STARTUP
    addl $16,%esp
#endif
    subl $12,%esp
    pushl %eax
#ifdef BSD32_V2
    call bsd32_v2_exit
#else
    call bsd32_process_exit
#endif
1:  ud2

#ifndef BSD32_V2
.section .text
.globl bsd32_process_exit,bsd32_after_exit
bsd32_process_exit:
    movl 4(%esp),%ebx
    movl $BSD32_SYS_PROCESS_EXIT,%eax
    int $BSD32_GATE
bsd32_after_exit:
    ud2
#endif
.section .note.GNU-stack,"",@progbits
