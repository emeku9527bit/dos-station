/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef ELF_DOS_PICO_FDLIBM_H
#define ELF_DOS_PICO_FDLIBM_H

#include <float.h>
#include <stdint.h>

/* Local binary64 adapter for the selected Picolibc source files. */
_Static_assert(__CHAR_BIT__ == 8 && sizeof(double) == sizeof(uint64_t) &&
               FLT_RADIX == 2 && DBL_MANT_DIG == 53 && DBL_MAX_EXP == 1024,
               "Picolibc math subset requires IEEE binary64");
_Static_assert(sizeof(int) == 4 && INT32_MIN == -INT32_MAX - 1,
               "Picolibc math subset requires 32-bit int");

#define _NEED_FLOAT64 1
#define _F_64(value) (value)
typedef double __float64;
typedef uint32_t __uint32_t;
typedef int32_t __int32_t;

static inline uint64_t pico_math_bits(double value)
{
    union { double value; uint64_t bits; } repr = { .value = value };
    return repr.bits;
}

static inline double pico_math_value(uint64_t bits)
{
    union { double value; uint64_t bits; } repr = { .bits = bits };
    return repr.value;
}

#define GET_HIGH_WORD(high, value) \
    ((high) = (uint32_t)(pico_math_bits(value) >> 32))
#define EXTRACT_WORDS(high, low, value) do { \
    uint64_t words = pico_math_bits(value); \
    (high) = (uint32_t)(words >> 32); \
    (low) = (uint32_t)words; \
} while (0)
#define INSERT_WORDS(value, high, low) \
    ((value) = pico_math_value(((uint64_t)(uint32_t)(high) << 32) | (uint32_t)(low)))
#define SET_HIGH_WORD(value, high) \
    INSERT_WORDS(value, high, pico_math_bits(value))
#define _asint64(value) ((int64_t)pico_math_bits(value))
#define _asfloat64(bits) pico_math_value(bits)
#define _exponent64(bits) ((int)(((uint64_t)(bits) >> 52) & 0x7ff))
#define unlikely(condition) __builtin_expect(!!(condition), 0)

/* These wrappers use the target C function ABI. The internal Picolibc
 * implementation names remain hidden in the shared object. */
#define PICO_MATH_EXPORT __attribute__((visibility("default")))
#define _MATH_ALIAS_d_d(name) \
    PICO_MATH_EXPORT double name(double x) { return name##64(x); }
#define _MATH_ALIAS_d_dd(name) \
    PICO_MATH_EXPORT double name(double x, double y) { return name##64(x, y); }
#define _MATH_ALIAS_d_dI(name) \
    PICO_MATH_EXPORT double name(double x, int *exponent) { return name##64(x, exponent); }

#endif
