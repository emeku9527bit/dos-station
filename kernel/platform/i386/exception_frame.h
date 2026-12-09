/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_EXCEPTION_FRAME_H
#define K32_EXCEPTION_FRAME_H
/* Shared by the preprocessed assembler and C. Byte offsets from saved GS. */
#define K32_VECTOR 48
#define K32_ERROR 52
#define K32_EIP 56
#define K32_CS 60
#define K32_FLAGS 64
#define K32_FRAME_SIZE 68
#define K32_EFLAGS_VM 0x00020000
#define K32_GATE_BYTES 8
#define K32_VECTOR_COUNT 256
#define K32_CODE_SELECTOR 8
#define K32_GATE_ATTRIBUTES 0x8e
#ifndef __ASSEMBLER__
#include <stddef.h>
#include <stdint.h>
struct k32_frame {
    uint32_t gs, fs, es, ds;
    uint32_t edi, esi, ebp, stub_esp, ebx, edx, ecx, eax;
    uint32_t vector, error, eip, cs, eflags;
};
#define FRAME_OFFSET(field, offset) _Static_assert(offsetof(struct k32_frame, field) == offset, #field)
FRAME_OFFSET(gs, 0);
FRAME_OFFSET(fs, 4);
FRAME_OFFSET(es, 8);
FRAME_OFFSET(ds, 12);
FRAME_OFFSET(edi, 16);
FRAME_OFFSET(esi, 20);
FRAME_OFFSET(ebp, 24);
FRAME_OFFSET(stub_esp, 28);
FRAME_OFFSET(ebx, 32);
FRAME_OFFSET(edx, 36);
FRAME_OFFSET(ecx, 40);
FRAME_OFFSET(eax, 44);
FRAME_OFFSET(vector, K32_VECTOR);
FRAME_OFFSET(error, K32_ERROR);
FRAME_OFFSET(eip, K32_EIP);
FRAME_OFFSET(cs, K32_CS);
FRAME_OFFSET(eflags, K32_FLAGS);
#undef FRAME_OFFSET
_Static_assert(sizeof(struct k32_frame) == K32_FRAME_SIZE, "CPL0 exception frame");
size_t k32_format_exception(char *out, size_t capacity, const struct k32_frame *frame);
#endif
#endif
