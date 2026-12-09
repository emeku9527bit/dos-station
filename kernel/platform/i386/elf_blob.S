/* SPDX-License-Identifier: BSD-2-Clause */
.section .rodata.k32_elf,"a",@progbits
.global k32_elf_blob,k32_elf_blob_end
k32_elf_blob:
.incbin K32_ELF_BLOB
k32_elf_blob_end:
.global k32_native_blob,k32_native_blob_end
k32_native_blob:
.incbin K32_NATIVE_BLOB
k32_native_blob_end:
.global k32_argv_blob,k32_argv_blob_end
k32_argv_blob:
.incbin K32_ARGV_BLOB
k32_argv_blob_end:
.section .note.GNU-stack,"",@progbits
