/* SPDX-License-Identifier: BSD-2-Clause */
.code16
.text
.globl _start
_start:
    xorw %cx, %cx
    movb 0x80, %cl
    movw %cx, %bx
    cmpb $13, 0x81(%bx)
    jne bad_tail

    movw $message, %dx
    movb $0x09, %ah
    int $0x21

    movw $0x81, %si
    jcxz done
print_tail:
    movb (%si), %dl
    movb $0x02, %ah
    int $0x21
    incw %si
    loop print_tail
done:
    movw $0x4c07, %ax
    int $0x21
bad_tail:
    movw $0x4c01, %ax
    int $0x21

message:
    .ascii "Hello from DOS$"
