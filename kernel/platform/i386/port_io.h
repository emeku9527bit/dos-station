/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_PORT_IO_H
#define K32_PORT_IO_H
#include <stdint.h>

static inline void k32_out8(uint16_t port, uint8_t byte)
{
    __asm__ volatile("outb %0,%1" :: "a"(byte), "Nd"(port) : "memory");
}

static inline uint8_t k32_in8(uint16_t port)
{
    uint8_t byte;
    __asm__ volatile("inb %1,%0" : "=a"(byte) : "Nd"(port) : "memory");
    return byte;
}

static inline void k32_out16(uint16_t port, uint16_t word)
{
    __asm__ volatile("outw %0,%1" :: "a"(word), "Nd"(port) : "memory");
}
#endif
