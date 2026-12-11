/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_VM86_CLOCK_H
#define K32_VM86_CLOCK_H

#include <bsd/kernel.h>

enum { VM86_CLOCK_COUNTS_PER_DAY = 86400u * K_TIMER_HZ, VM86_BIOS_TICKS_PER_DAY = 0x1800b0u };
_Static_assert(VM86_CLOCK_COUNTS_PER_DAY <= (UINT32_MAX >> 4), "32-bit clock division intermediate");

struct k32_vm86_clock {
    uint64_t last_day;
    bool sampled;
};

/* Base 16 keeps division in 32-bit arithmetic on freestanding i386. */
static inline uint64_t k32_vm86_clock_divide_day(uint64_t count, uint32_t *remainder)
{
    uint64_t days = 0;
    uint32_t rest = 0;
    for (unsigned bits = 64; bits;) {
        bits -= 4;
        uint32_t part = (rest << 4) | (uint32_t)((count >> bits) & 15);
        days = (days << 4) | (part / VM86_CLOCK_COUNTS_PER_DAY);
        rest = part % VM86_CLOCK_COUNTS_PER_DAY;
    }
    *remainder = rest;
    return days;
}

static inline uint32_t k32_vm86_clock_read(struct k32_vm86_clock *clock, uint64_t count, bool *midnight)
{
    uint32_t fraction;
    uint64_t day = k32_vm86_clock_divide_day(count, &fraction);
    *midnight = clock->sampled && day > clock->last_day;
    clock->last_day = day;
    clock->sampled = true;
    return (uint32_t)k32_vm86_clock_divide_day((uint64_t)fraction * VM86_BIOS_TICKS_PER_DAY, &fraction);
}

#endif
