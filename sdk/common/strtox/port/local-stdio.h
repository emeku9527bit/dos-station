/* SPDX-License-Identifier: BSD-2-Clause
 * Integer conversion needs ordinary ASCII whitespace and digits. */
#ifndef BSD_SDK_STRTOX_LOCAL_H
#define BSD_SDK_STRTOX_LOCAL_H

#include <bsd/errno.h>
#include <bsd/stdlib.h>
#include <limits.h>
#include <stddef.h>

#ifdef BSD_LIBC_SHARED
/* The hidden alias binds the library's accesses to its own exported storage. */
extern int bsd_libc_errno __attribute__((visibility("hidden")));
#undef errno
#define errno bsd_libc_errno
#endif

#define __fallthrough __attribute__((fallthrough))
#define __HAVE_BUILTIN_ADD_OVERFLOW 0
#define __HAVE_BUILTIN_MUL_OVERFLOW 0

#define TOLOWER(c) ascii_lower(c)
#define isspace(c) ascii_space(c)

static inline unsigned int ascii_lower(unsigned int c)
{
  return c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : c;
}

static inline int ascii_space(unsigned int c)
{
  return c == ' ' || (c >= '\t' && c <= '\r');
}

static inline unsigned int digit_to_val(unsigned int c)
{
  if (c >= '0' && c <= '9')
    return c - '0';
  c = ascii_lower(c);
  return c >= 'a' && c <= 'z' ? c - 'a' + 10u : 36u;
}

#endif
