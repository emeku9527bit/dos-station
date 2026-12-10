/* SPDX-License-Identifier: BSD-2-Clause */
/* Compile the single-threaded, non-debug allocator without the upstream SDK. */
#define __MALLOC_SMALL_BUCKET 0
/* Keep instrumentation enabled when testing this code on the host. */
#define __disable_sanitizer
#define __align_down(value, alignment) ((value) & ~((alignment) - 1u))
#define __align_up(value, alignment) __align_down((value) + ((alignment) - 1u), alignment)
