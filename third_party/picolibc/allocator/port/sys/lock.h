/* SPDX-License-Identifier: BSD-2-Clause */
/* Each loaded foreground Native64 image has its own single-threaded arena. */
#define __LIBC_LOCK() ((void)0)
#define __LIBC_UNLOCK() ((void)0)
