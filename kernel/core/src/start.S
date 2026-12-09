.code32
.section .text
.global _kernel_entry
.extern kernel_main
.extern __bss_start
.extern __bss_end
_kernel_entry:
    cli
    cld
    movl $0x90000, %esp
    /* Raw binaries omit BSS: establish the C zero-initialization contract. */
    xorl %eax, %eax
    movl $__bss_start, %edi
    movl $__bss_end, %ecx
    subl %edi, %ecx
    rep stosb
    call kernel_main
1:  hlt
    jmp 1b
.section .note.GNU-stack,"",@progbits

