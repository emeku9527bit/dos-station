/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/abi32.h>
#include <bsd/errno.h>

_Static_assert(EINVAL == -BSD32_EINVAL, "Native32 EINVAL");
_Static_assert(ERANGE == -BSD32_ERANGE, "Native32 ERANGE");

int bsd_heap_errno;
#ifdef BSD_LIBC_SHARED
extern int bsd_libc_errno __attribute__((alias("bsd_heap_errno"), visibility("hidden")));
#endif
