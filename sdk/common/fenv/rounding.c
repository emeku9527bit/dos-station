/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/fenv.h>
#include <stdbool.h>
#include <stdint.h>
#ifdef __i386__
#include "cpuid32.h"
#endif

enum { X87_SHIFT = 10, SSE_SHIFT = 13, ROUND_BITS = 3 };
enum { NO_FP, X87_ONLY, X87_SSE2 };

static int rounding_units(void)
{
#ifdef __i386__
  uint32_t flags;
  __asm__ volatile("pushfl; popl %0" : "=r"(flags));
  const uint32_t features = x86_i386_cpu_features(flags);
  if (!(features & X86_CPUID_X87)) return NO_FP;
  return (features & X86_SSE2_CONTEXT) == X86_SSE2_CONTEXT ? X87_SSE2 : X87_ONLY;
#else
  return X87_SSE2;
#endif
}

struct control_words {
  uint32_t mxcsr;
  uint16_t x87;
};

static struct control_words read_controls(bool sse2)
{
  struct control_words control = {0};
  if (sse2) __asm__ volatile("stmxcsr %0" : "=m"(control.mxcsr));
  __asm__ volatile("fnstcw %0" : "=m"(control.x87));
  return control;
}

int fegetround(void)
{
  const int units = rounding_units();
  if (units == NO_FP) return -1;
  const struct control_words control = read_controls(units == X87_SSE2);
  const int x87 = (control.x87 >> X87_SHIFT) & ROUND_BITS;
  if (units == X87_ONLY) return x87;
  const int sse = (int)(control.mxcsr >> SSE_SHIFT) & ROUND_BITS;
  return x87 == sse ? x87 : -1;
}

int fesetround(int mode)
{
  const unsigned int selected = (unsigned int)mode;
  if (selected > ROUND_BITS)
    return -1;

  const int units = rounding_units();
  if (units == NO_FP) return -1;
  struct control_words control = read_controls(units == X87_SSE2);
  control.x87 = (uint16_t)((control.x87 & ~(ROUND_BITS << X87_SHIFT)) |
                           (selected << X87_SHIFT));
  __asm__ volatile("fldcw %0" : : "m"(control.x87));
  if (units == X87_SSE2) {
    control.mxcsr = (control.mxcsr & ~((uint32_t)ROUND_BITS << SSE_SHIFT)) |
                     (selected << SSE_SHIFT);
    __asm__ volatile("ldmxcsr %0" : : "m"(control.mxcsr));
  }
  return 0;
}
