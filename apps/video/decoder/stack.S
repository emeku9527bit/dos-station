/* SPDX-License-Identifier: BSD-2-Clause */
.section .text
.globl video_decoder_stack
.type video_decoder_stack, @function
video_decoder_stack:
    push %ebp
    mov %esp, %ebp
    mov 8(%ebp), %esp
    and $-16, %esp
    sub $12, %esp
    pushl 16(%ebp)
    call *12(%ebp)
    leave
    ret
.size video_decoder_stack, . - video_decoder_stack
.section .note.GNU-stack,"",@progbits
