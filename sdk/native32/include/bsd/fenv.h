/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_NATIVE32_FENV_H
#define BSD_NATIVE32_FENV_H

#define FE_TONEAREST  0
#define FE_DOWNWARD   1
#define FE_UPWARD     2
#define FE_TOWARDZERO 3

/* Returns -1 without an x87 context or when the enabled units disagree. */
int fegetround(void);

/* Changes only rounding fields. Invalid modes and absent x87 return -1. */
int fesetround(int mode);

#endif
