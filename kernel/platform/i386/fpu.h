/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_FPU_H
#define K32_FPU_H
#include <stdbool.h>
#include <stdint.h>

struct k32_x87 {
    uint32_t control, status, tags, instruction_offset, opcode_selector, data_offset, data_selector;
    unsigned char registers[80];
};

#ifdef K32_ELF32
struct k32_fx_image {
    uint16_t control;
    unsigned char environment[22];
    uint32_t mxcsr, mxcsr_mask;
    unsigned char registers[480];
};
#endif

struct k32_fp_context {
    uint32_t cr0, cr4;
    bool x87, simd_control;
#ifdef K32_ELF32
    bool sse2;
    _Alignas(16)
#endif
    union {
        struct k32_x87 x87;
#ifdef K32_ELF32
        struct k32_fx_image fx;
#endif
    } saved;
};

void k32_fp_enter(struct k32_fp_context *, uint32_t flags);
void k32_fp_leave(const struct k32_fp_context *);
#endif
