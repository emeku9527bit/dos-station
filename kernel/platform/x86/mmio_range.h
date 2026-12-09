/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_X86_MMIO_RANGE_H
#define BSD_X86_MMIO_RANGE_H
#include <bsd/kernel.h>

#define X86_MMIO_PAGES 64u
#define X86_MMIO_RANGES 16u

struct x86_mmio_range {
  uint64_t base;
  size_t offset, length, first, pages;
};
struct x86_mmio_window {
  struct x86_mmio_range ranges[X86_MMIO_RANGES];
  size_t count, used;
};
struct x86_mmio_plan {
  struct x86_mmio_range range;
  bool existing;
};

/* The caller commits this plan only after every alias check and allocation
 * succeeds. A repeat of the exact requested byte range shares its one mapping.
 * Any other request that would share a physical page is a conflict. */
static inline int x86_mmio_prepare(const struct x86_mmio_window *w,
                                   size_t page_limit, uint64_t limit, uint64_t address, size_t length,
                                   struct x86_mmio_plan *plan) {
  if (!length || address < UINT64_C(0x100000)) return K_EINVAL;
  if (address >= limit || length > limit - address) return K_ERANGE;
  size_t offset = (size_t)(address & (K_PAGE_SIZE - 1));
  if (length > page_limit * K_PAGE_SIZE - offset) return K_ENOMEM;
  size_t pages = (offset + length + K_PAGE_SIZE - 1) / K_PAGE_SIZE;
  uint64_t base = address - offset;
  if (pages * K_PAGE_SIZE > limit - base) return K_ERANGE;
  uint64_t end = base + pages * K_PAGE_SIZE;
  for (size_t i = 0; i < w->count; ++i) {
    const struct x86_mmio_range *r = &w->ranges[i];
    if (base == r->base && offset == r->offset && length == r->length) {
      *plan = (struct x86_mmio_plan){*r, true};
      return K_OK;
    }
    if (base < r->base + r->pages * K_PAGE_SIZE && r->base < end) return K_EBUSY;
  }
  if (w->count == X86_MMIO_RANGES || pages > page_limit - w->used)
    return K_ENOMEM;
  *plan = (struct x86_mmio_plan){{base, offset, length, w->used, pages}, false};
  return K_OK;
}
#endif
