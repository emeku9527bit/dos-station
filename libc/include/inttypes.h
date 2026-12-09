/* SPDX-License-Identifier: BSD-2-Clause; selected TinyUSB debug format macros. */
#ifndef BSD_DOS_INTTYPES_H
#define BSD_DOS_INTTYPES_H
#include <stdint.h>
#define PRIu32 "u"
#define PRIx32 "x"
#define PRIX32 "X"
#if __SIZEOF_POINTER__ == 8
#define PRIxPTR "lx"
#else
#define PRIxPTR "x"
#endif
#endif
