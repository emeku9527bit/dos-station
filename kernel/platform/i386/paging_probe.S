/* SPDX-License-Identifier: BSD-2-Clause */
.text
.code32
.globl k32_page_fault_probe, k32_fault_instruction
k32_page_fault_probe:
    movl 4(%esp),%eax
k32_fault_instruction:
#if K32_PAGING_TEST == 1
    movl (%eax),%eax
#else
    movl $0x11223344,(%eax)
#endif
    ret
.section .note.GNU-stack,"",@progbits
