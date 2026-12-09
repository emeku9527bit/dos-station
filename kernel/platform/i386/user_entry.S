/* SPDX-License-Identifier: BSD-2-Clause */
#include "user32.h"
#include "exception_frame.h"
.text
.code32
.globl k32_load_user_gdt
k32_load_user_gdt:
    movl 4(%esp),%eax
    lgdt (%eax)
    ljmp $8,$1f
1:
    movw $16,%ax
    movw %ax,%ds
    movw %ax,%es
    movw %ax,%fs
    movw %ax,%gs
    movw %ax,%ss
    movw $K32_USER_TR,%ax
    ltr %ax
    ret

.globl k32_enter_user
k32_enter_user:
    movl 4(%esp),%eax
    movl 8(%esp),%edx
    pushfl
    pushal
    movl %esp,k32_saved_kernel_sp
    pushl $K32_USER_DS
    pushl %edx
    pushl $K32_USER_ENTRY_FLAGS
    pushl $K32_USER_CS
    pushl %eax
    movw $K32_USER_DS,%ax
    movw %ax,%ds
    movw %ax,%es
    movw %ax,%fs
    movw %ax,%gs
    xorl %eax,%eax
    xorl %ebx,%ebx
    xorl %ecx,%ecx
    xorl %edx,%edx
    xorl %esi,%esi
    xorl %edi,%edi
    xorl %ebp,%ebp
    iret

#if defined(K32_PROCESSES) || defined(K32_VM86)
.globl k32_resume_user
k32_resume_user:
    movl 4(%esp),%eax
    pushfl
    pushal
    movl %esp,k32_saved_kernel_sp
    movl %eax,%esp
    jmp k32_restore_frame
#endif

#ifdef K32_VM86
.globl k32_enter_vm86
k32_enter_vm86:
    movl 4(%esp),%eax
    pushfl
    pushal
    movl %esp,k32_saved_kernel_sp
    /* IRET restores GS, FS, DS, ES and SS as virtual-8086 segments. */
    pushl %eax
    pushl %eax
    pushl %eax
    pushl %eax
    pushl %eax
    pushl $0xfffe
    pushl $(K32_EFLAGS_VM | K32_USER_ENTRY_FLAGS)
    pushl %eax
    pushl $0x100
    xorl %eax,%eax
    xorl %ebx,%ebx
    xorl %ecx,%ecx
    xorl %edx,%edx
    xorl %esi,%esi
    xorl %edi,%edi
    xorl %ebp,%ebp
    iret
#endif

.globl k32_leave_user
k32_leave_user:
    /* Common entry already loaded kernel segments and IF is clear. */
    movl k32_saved_kernel_sp,%esp
    movl $0,k32_saved_kernel_sp
    movb $0,k32_exception_busy
    popal
    popfl
    ret
.section .note.GNU-stack,"",@progbits
