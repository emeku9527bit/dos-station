/* SPDX-License-Identifier: BSD-2-Clause */
.code32
.arch i386
.section .text.entry,"ax"
.global _kernel_entry
.extern kernel32_main
_kernel_entry:
    cli
    cld
    movl $__stack_top, %esp
    xorl %ebp, %ebp
.ifdef K32_E820
    call k32_install_idt
.if K32_EXCEPTION_TEST == 4
    call k32_run_exception_probe
.endif
    call kernel32_boot_validate
.endif
    xorl %eax, %eax
    movl $__bss_start, %edi
    movl $__bss_end, %ecx
    subl %edi, %ecx
    rep stosb
    /* i386 C ABI: 16-byte aligned ESP immediately before CALL, DF=0.
     * C entry sees return address at ESP, (ESP+4) aligned. No arguments. */
.ifdef K32_E820
.if K32_EXCEPTION_TEST > 0 && K32_EXCEPTION_TEST < 4
    call k32_run_exception_probe
.endif
.endif
    call kernel32_main
1:  hlt
    jmp 1b
.section .note.GNU-stack,"",@progbits
