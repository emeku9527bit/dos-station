/* SPDX-License-Identifier: BSD-2-Clause */
#include "../x86/ahci.h"

uint32_t bsd_in32(uint16_t port)
{
    uint32_t value;
    __asm__ volatile("inl %1,%0" : "=a"(value) : "Nd"(port) : "memory");
    return value;
}
void bsd_out32(uint16_t port,uint32_t value)
{
    __asm__ volatile("outl %0,%1" :: "a"(value), "Nd"(port) : "memory");
}
void x86_dma_fence(void)
{
    /* Memory XCHG is implicitly locked, including on a 486. */
    uint32_t word = 0, value = 0;
    __asm__ volatile("xchgl %0,%1" : "+r"(value), "+m"(word) :: "memory");
}
