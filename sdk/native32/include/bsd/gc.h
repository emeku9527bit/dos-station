/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_NATIVE32_GC_H
#define BSD_NATIVE32_GC_H

#include <stddef.h>

/* Experimental Native32 v2, single-threaded process. Supply stable,
 * pointer-aligned writable image ranges that contain static roots. */
struct bsd32_gc_root_range {
  void *base;
  size_t bytes;
};

/* Call once from the main stack before allocating. Returns 0 or a negative
 * Native32 error. Roots remain registered until process exit. */
int bsd32_gc_init(const struct bsd32_gc_root_range *roots, size_t count);

/* The default initializer requests 192 KiB. The sized initializer takes a
 * 4 KiB multiple from 96 through 192 KiB, inclusive. */
int bsd32_gc_init_sized(const struct bsd32_gc_root_range *roots, size_t count, size_t arena_bytes);

/* Allocation returns NULL before initialization or on exhaustion.
 * Atomic objects are opaque to tracing. */
void *GC_malloc(size_t bytes);
void *GC_malloc_atomic(size_t bytes);
void GC_gcollect(void);

#endif
