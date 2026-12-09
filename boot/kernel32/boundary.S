/* SPDX-License-Identifier: BSD-2-Clause */
.section .k32_boundary,"a",@progbits
.global k32_boundary_sector
k32_boundary_sector:
.set i,0
.rept 128
.long 0x6139c000+i
.set i,i+1
.endr
.section .note.GNU-stack,"",@progbits
