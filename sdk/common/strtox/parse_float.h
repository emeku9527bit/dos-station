/* SPDX-License-Identifier: BSD-2-Clause */
#include "port/local-stdio.h"
#include <bsd/fenv.h>
#include <stdbool.h>
#include <stdint.h>

/* A finite encoding or midpoint has a significand of at most P+1
 * bits. Its terminating decimal uses at most 113 significant digits for
 * binary32 (25 bits times 5^150), or 768 for binary64 (54 bits times
 * 5^1075). Higher input digits can only add a sticky tail to a boundary. */
#ifdef BSD_PARSE_BINARY64
typedef uint64_t encoding;
typedef double scalar;
#define CONVERT strtod
#define SIGN_BIT (UINT64_C(1) << 63)
#define INFINITY_BITS UINT64_C(0x7ff0000000000000)
enum { DECIMAL_DIGITS = 800, HEX_DIGITS = 16, LIMBS = 172, FRACTION_BITS = 52,
       MIN_EXPONENT = -1022, MAX_EXPONENT = 1023, MIN_DECADE = -324, MAX_DECADE = 309 };
_Static_assert(__FLT_RADIX__ == 2 && __DBL_MANT_DIG__ == 53 && __DBL_MAX_EXP__ == 1024 &&
               sizeof(double) == sizeof(uint64_t), "binary64 required");
#else
typedef uint32_t encoding;
typedef float scalar;
#define CONVERT strtof
#define SIGN_BIT (UINT32_C(1) << 31)
#define INFINITY_BITS UINT32_C(0x7f800000)
enum { DECIMAL_DIGITS = 128, HEX_DIGITS = 8, LIMBS = 28, FRACTION_BITS = 23,
       MIN_EXPONENT = -126, MAX_EXPONENT = 127, MIN_DECADE = -45, MAX_DECADE = 39 };
_Static_assert(__FLT_RADIX__ == 2 && __FLT_MANT_DIG__ == 24 && __FLT_MAX_EXP__ == 128 &&
               sizeof(float) == sizeof(uint32_t), "binary32 required");
#endif
#define MIN_NORMAL ((encoding)1 << FRACTION_BITS)
enum { MIN_SUBNORMAL_EXPONENT = MIN_EXPONENT - FRACTION_BITS };

struct integer {
    uint16_t word[LIMBS];
    unsigned used;
};

/* The retained decimal integer is below 10^DECIMAL_DIGITS and the
 * denominator is at most 5^(DECIMAL_DIGITS - MIN_DECADE). The largest
 * normalized remainder and its guard bit fit in 448 or 2752 bits. */
static void multiply_add(struct integer *v, uint32_t factor, uint32_t carry)
{
    for (unsigned i = 0; i < v->used; ++i) {
        uint32_t part = v->word[i] * factor + carry;
        v->word[i] = (uint16_t)part;
        carry = part >> 16;
    }
    if (carry) v->word[v->used++] = (uint16_t)carry;
}

static void shift_left(struct integer *v, unsigned bits)
{
    while (bits >= 16) {
        multiply_add(v, 65536, 0);
        bits -= 16;
    }
    if (bits) multiply_add(v, 1u << bits, 0);
}

static int bit_length(const struct integer *v)
{
    int bits = (int)(v->used - 1) * 16;
    for (unsigned top = v->word[v->used - 1]; top; top >>= 1) ++bits;
    return bits;
}

static int compare(const struct integer *a, const struct integer *b)
{
    if (a->used != b->used) return a->used < b->used ? -1 : 1;
    for (unsigned i = a->used; i > 0; --i)
        if (a->word[i-1] != b->word[i-1]) return (int)a->word[i-1] - (int)b->word[i-1];
    return 0;
}

static void subtract(struct integer *a, const struct integer *b)
{
    unsigned borrow = 0;
    for (unsigned i = 0; i < a->used; ++i) {
        unsigned part = (i < b->used ? b->word[i] : 0u) + borrow;
        borrow = a->word[i] < part;
        a->word[i] = (uint16_t)(a->word[i] - part);
    }
    while (a->used && !a->word[a->used - 1]) --a->used;
}

static int return_rounding_mode(void)
{
#ifdef __i386__
    uint16_t control;
    __asm__ volatile("fnstcw %0" : "=m"(control));
    return (control >> 10) & 3;
#elif defined(__x86_64__)
    uint32_t mxcsr;
    __asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
    return (mxcsr >> 13) & 3;
#else
#error Native floating-point conversion requires an x86 return ABI
#endif
}

static encoding out_of_range(bool overflow, bool away, int mode)
{
    errno = ERANGE;
    if (overflow) return (away || mode == FE_TONEAREST) ? INFINITY_BITS : INFINITY_BITS - 1;
    return away ? 1 : 0;
}

/* order is the radix-point position relative to the first significant
 * digit plus the explicit exponent, in bits for hex and decades for decimal. */
static encoding round_magnitude(struct integer *n, unsigned kept, bool hex, int64_t order,
                                bool sticky, bool negative)
{
    int mode = return_rounding_mode();
    bool away = mode == (negative ? FE_DOWNWARD : FE_UPWARD);
    if (order > (hex ? MAX_EXPONENT + 5 : MAX_DECADE)) return out_of_range(true, away, mode);
    if (order < (hex ? MIN_SUBNORMAL_EXPONENT - 3 : MIN_DECADE)) return out_of_range(false, away, mode);
    int power = (int)order - (hex ? 4 : 1) * (int)kept;
    struct integer d = {.word = {1}, .used = 1};
    if (!hex) {
        /* n * 10^power = (n * 5^power) * 2^power. */
        struct integer *scaled = power < 0 ? &d : n;
        unsigned fives = (unsigned)(power < 0 ? -power : power);
        while (fives >= 6) {
            multiply_add(scaled, 15625, 0);
            fives -= 6;
        }
        while (fives--) multiply_add(scaled, 5, 0);
    }

    int shift = bit_length(n) - bit_length(&d);
    if (shift < 0) shift_left(n, (unsigned)-shift);
    else shift_left(&d, (unsigned)shift);
    int exponent = power + shift;
    if (compare(n, &d) < 0) {
        multiply_add(n, 2, 0);
        --exponent;
    }
    if (exponent > MAX_EXPONENT) return out_of_range(true, away, mode);
    if (exponent < MIN_SUBNORMAL_EXPONENT - 1) return out_of_range(false, away, mode);

    /* n/d is in [1,2). For subnormals, stop at the smallest representable bit.
     * After the last bit, n/d is twice the exact remaining fraction. */
    int digits = exponent < MIN_EXPONENT ? exponent - MIN_SUBNORMAL_EXPONENT + 1 : FRACTION_BITS + 1;
    encoding bits = 0;
    for (int i = 0; i < digits; ++i) {
        bits <<= 1;
        if (compare(n, &d) >= 0) {
            subtract(n, &d);
            bits |= 1;
        }
        multiply_add(n, 2, 0);
    }
    bool inexact = n->used || sticky;
    int half = compare(n, &d);
    bool increment = mode == FE_TONEAREST
        ? (half > 0 || (half == 0 && (sticky || (bits & 1))))
        : (inexact && away);
    if (exponent >= MIN_EXPONENT) bits += (encoding)(exponent - MIN_EXPONENT) << FRACTION_BITS;
    bits += increment;
    if (bits == INFINITY_BITS || (inexact && bits < MIN_NORMAL)) errno = ERANGE;
    return bits;
}

static bool prefix(const char *p, const char *word)
{
    while (*word)
        if (ascii_lower((unsigned char)*p++) != (unsigned char)*word++) return false;
    return true;
}

static int64_t read_exponent(const char **cursor)
{
    const char *p = *cursor + 1;
    bool negative = *p == '-';
    if (negative || *p == '+') ++p;
    if (*p < '0' || *p > '9') return 0;
    int64_t value = 0;
    /* This cap exceeds four times any addressable native input length. */
    const int64_t cap = INT64_MAX / 2;
    do {
        value = value <= (cap - 9) / 10 ? value * 10 + (*p - '0') : cap;
        ++p;
    } while (*p >= '0' && *p <= '9');
    *cursor = p;
    return negative ? -value : value;
}

scalar CONVERT(const char *text, char **end)
{
    const char *p = text;
    while (ascii_space((unsigned char)*p)) ++p;
    bool negative = *p == '-';
    if (negative || *p == '+') ++p;
    encoding bits = 0;
    if (prefix(p, "inf")) {
        p += 3;
        if (prefix(p, "inity")) p += 5;
        bits = INFINITY_BITS;
    } else if (prefix(p, "nan")) {
        p += 3;
        if (*p == '(') {
            const char *tag = p + 1;
            while (digit_to_val((unsigned char)*tag) < 36 || *tag == '_') ++tag;
            if (*tag == ')') p = tag + 1;
        }
        bits = INFINITY_BITS | (MIN_NORMAL >> 1); /* The native profile uses one quiet-NaN payload. */
    } else {
        bool hex = p[0] == '0' && ascii_lower((unsigned char)p[1]) == 'x' &&
            (digit_to_val((unsigned char)p[2]) < 16 ||
             (p[2] == '.' && digit_to_val((unsigned char)p[3]) < 16));
        if (hex) p += 2;
        unsigned base = hex ? 16 : 10, limit = hex ? HEX_DIGITS : DECIMAL_DIGITS;
        struct integer n = {0};
        unsigned kept = 0;
        int64_t order = 0;
        bool point = false, any = false, sticky = false;
        for (;; ++p) {
            if (*p == '.' && !point) { point = true; continue; }
            unsigned digit = digit_to_val((unsigned char)*p);
            if (digit >= base) break;
            any = true;
            if (!kept && !digit) {
                if (point) --order;
            } else {
                if (!point) ++order;
                if (kept < limit) {
                    multiply_add(&n, base, digit);
                    ++kept;
                } else if (digit) sticky = true;
            }
        }
        if (!any) {
            if (end) *end = (char *)text;
            return 0;
        }
        if (hex) order *= 4;
        if (ascii_lower((unsigned char)*p) == (unsigned)(hex ? 'p' : 'e'))
            order += read_exponent(&p);
        if (kept) bits = round_magnitude(&n, kept, hex, order, sticky, negative);
    }
    if (end) *end = (char *)p;
    union { encoding bits; scalar value; } result = {.bits = bits | (negative ? SIGN_BIT : 0)};
    return result.value;
}
