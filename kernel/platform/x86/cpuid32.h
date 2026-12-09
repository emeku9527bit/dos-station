/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_X86_CPUID32_H
#define BSD_X86_CPUID32_H
#include <stdbool.h>
#include <stdint.h>

enum {
    X86_CPUID_X87 = 1u << 0, X86_CPUID_VME = 1u << 1, X86_CPUID_FXSR = 1u << 24,
    X86_CPUID_SSE = 1u << 25, X86_CPUID_SSE2 = 1u << 26,
    X86_SSE2_CONTEXT = X86_CPUID_X87 | X86_CPUID_FXSR | X86_CPUID_SSE | X86_CPUID_SSE2,
};

static inline bool x86_i386_can_toggle_flag(uint32_t flags, uint32_t mask)
{
    uint32_t after;
    __asm__ volatile("pushl %2; popfl; pushfl; popl %0; pushl %1; popfl"
                     : "=&r"(after) : "r"(flags), "r"(flags ^ mask) : "cc", "memory");
    return ((flags ^ after) & mask) != 0;
}

/* An early 486 can implement paging without CPUID or CR4. */
static inline uint32_t x86_i386_cpu_features(uint32_t flags)
{
    if (!x86_i386_can_toggle_flag(flags, 1u << 21)) return 0;
    uint32_t maximum, eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(maximum), "=b"(ebx), "=c"(ecx), "=d"(edx) : "0"(0));
    if (maximum < 1) return 0;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "0"(1));
    return edx;
}
#endif
