/* SPDX-License-Identifier: BSD-2-Clause */
#include "fpu.h"
#include "../x86/cpuid32.h"
#include <stddef.h>

enum {
    CR0_MP = 1u << 1, CR0_EM = 1u << 2, CR0_TS = 1u << 3, CR0_NE = 1u << 5,
    CR4_OSFXSR = 1u << 9, CR4_OSXMMEXCPT = 1u << 10, CR4_OSXSAVE = 1u << 18,
};

_Static_assert(sizeof(struct k32_x87) == 108 && offsetof(struct k32_x87, registers) == 28,
               "32-bit protected-mode x87 environment and registers");
const struct k32_x87 k32_initial_x87 = {.control = 0x037fu, .tags = 0xffffu};

#ifdef K32_ELF32
_Static_assert(sizeof(struct k32_fx_image) == 512 && offsetof(struct k32_fx_image, mxcsr) == 24,
               "legacy FXSAVE layout");
_Static_assert(_Alignof(struct k32_fp_context) >= 16 && offsetof(struct k32_fp_context, saved) % 16 == 0,
               "FXSAVE operand alignment");

_Alignas(16) const struct k32_fx_image k32_initial_fx = {.control = 0x037fu, .mxcsr = 0x1f80u};
#endif

void k32_fp_enter(struct k32_fp_context *context, uint32_t flags)
{
    uint32_t features = x86_i386_cpu_features(flags);
    context->x87 = (features & X86_CPUID_X87) != 0;
#ifdef K32_ELF32
    context->sse2 = (features & X86_SSE2_CONTEXT) == X86_SSE2_CONTEXT;
#endif
    context->simd_control = (features & (X86_CPUID_FXSR | X86_CPUID_SSE)) != 0;
    __asm__ volatile("mov %%cr0,%0" : "=r"(context->cr0) :: "memory");
    if (context->simd_control) {
        __asm__ volatile("mov %%cr4,%0" : "=r"(context->cr4) :: "memory");
        uint32_t cr4 = context->cr4 & ~(CR4_OSFXSR | CR4_OSXMMEXCPT | CR4_OSXSAVE);
#ifdef K32_ELF32
        if (context->sse2) cr4 |= CR4_OSFXSR | CR4_OSXMMEXCPT;
#endif
        __asm__ volatile("mov %0,%%cr4" :: "r"(cr4) : "memory");
    }
    if (context->x87) {
        uint32_t cr0 = (context->cr0 & ~(CR0_EM | CR0_TS)) | CR0_MP | CR0_NE;
        __asm__ volatile("mov %0,%%cr0" :: "r"(cr0) : "memory");
#ifdef K32_ELF32
        if (context->sse2) {
            __asm__ volatile("fxsave %0; fxrstor %1" : "=m"(context->saved.fx) : "m"(k32_initial_fx) : "memory");
            return;
        }
#endif
        __asm__ volatile("fnsave %0; frstor %1" : "=m"(context->saved.x87) : "m"(k32_initial_x87) : "memory");
    } else {
        uint32_t cr0 = context->cr0 | CR0_MP | CR0_EM | CR0_TS;
        __asm__ volatile("mov %0,%%cr0" :: "r"(cr0) : "memory");
    }
}

void k32_fp_leave(const struct k32_fp_context *context)
{
#ifdef K32_ELF32
    if (context->sse2)
        __asm__ volatile("fnclex; fxrstor %0" :: "m"(context->saved.fx) : "memory");
    else
#endif
    if (context->x87)
        __asm__ volatile("fnclex; frstor %0" :: "m"(context->saved.x87) : "memory");
    __asm__ volatile("mov %0,%%cr0" :: "r"(context->cr0) : "memory");
    if (context->simd_control)
        __asm__ volatile("mov %0,%%cr4" :: "r"(context->cr4) : "memory");
}
