/* SPDX-License-Identifier: BSD-2-Clause */
#include <stddef.h>
#include <limits.h>

/* The inline bucket helpers are compiled even when unused. */
static inline unsigned stdc_bit_width(size_t value)
{
    return value ? sizeof(unsigned long long) * CHAR_BIT - __builtin_clzll(value) : 0;
}
