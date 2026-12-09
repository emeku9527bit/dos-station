/* SPDX-License-Identifier: BSD-2-Clause */
#include <stdint.h>

/* GCC's i386 calling convention for unsigned double-word division. */
uint64_t __udivmoddi4(uint64_t numerator, uint64_t denominator, uint64_t *remainder)
{
    if (!denominator)
        __builtin_trap();

    uint64_t quotient = 0;
    uint64_t bit = 1;
    while (denominator <= (numerator >> 1)) {
        denominator <<= 1;
        bit <<= 1;
    }
    do {
        if (numerator >= denominator) {
            numerator -= denominator;
            quotient |= bit;
        }
        denominator >>= 1;
        bit >>= 1;
    } while (bit);

    if (remainder)
        *remainder = numerator;
    return quotient;
}

uint64_t __udivdi3(uint64_t numerator, uint64_t denominator)
{
    return __udivmoddi4(numerator, denominator, 0);
}

uint64_t __umoddi3(uint64_t numerator, uint64_t denominator)
{
    uint64_t remainder;
    __udivmoddi4(numerator, denominator, &remainder);
    return remainder;
}
