/* SPDX-License-Identifier: BSD-2-Clause */
.code32
.text
.globl k32_run_exception_probe
k32_run_exception_probe:
#if K32_EXCEPTION_TEST == 1
    pushal
    movl %esp, %ebp
    movl $0x12345678,%eax
    movl $0x23456789,%ebx
    movl $0x3456789a,%ecx
    movl $0x456789ab,%edx
    movl $0x56789abc,%esi
    movl $0x6789abcd,%edi
    cmpl %eax,%eax
    stc
    int3
.globl k32_bp_plain
k32_bp_plain:
    pushfl
    andl $0x641,(%esp)
    cmpl $0x41,(%esp)
    jne fail
    addl $4,%esp
    cmpl %ebp,%esp
    jne fail
    cmpl $0x12345678,%eax
    jne fail
    cmpl $0x23456789,%ebx
    jne fail
    cmpl $0x3456789a,%ecx
    jne fail
    cmpl $0x456789ab,%edx
    jne fail
    cmpl $0x56789abc,%esi
    jne fail
    cmpl $0x6789abcd,%edi
    jne fail
    /* Null FS tests that the handler substitutes and restores segments. */
    xorl %eax,%eax
    movw %ax,%fs
    movl $0x12345678,%eax
    cmpl %eax,%eax
    stc
    std
    int3
.globl k32_bp_df
k32_bp_df:
    pushfl
    cld
    andl $0x641,(%esp)
    cmpl $0x441,(%esp)
    jne fail
    addl $4,%esp
    cmpl %ebp,%esp
    jne fail
    cmpl $0x12345678,%eax
    jne fail
    cmpl $0x23456789,%ebx
    jne fail
    cmpl $0x3456789a,%ecx
    jne fail
    cmpl $0x456789ab,%edx
    jne fail
    cmpl $0x56789abc,%esi
    jne fail
    cmpl $0x6789abcd,%edi
    jne fail
    movw %fs,%ax
    testw %ax,%ax
    jne fail
    movw $16,%ax
    movw %ax,%fs
    popal
    ret
fail:
    cld
    jmp k32_exception_stop
#elif K32_EXCEPTION_TEST == 2 || K32_EXCEPTION_TEST == 4
    xorl %eax,%eax
    xorl %edx,%edx
    xorl %ecx,%ecx
.globl k32_fault_site
k32_fault_site:
    divl %ecx
    jmp k32_exception_stop
#elif K32_EXCEPTION_TEST == 3
    movw $0x18,%ax
.globl k32_fault_site
k32_fault_site:
    movw %ax,%ds
    jmp k32_exception_stop
#endif
.section .note.GNU-stack,"",@progbits
