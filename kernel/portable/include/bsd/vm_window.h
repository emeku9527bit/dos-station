/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_VM_WINDOW_H
#define BSD_VM_WINDOW_H
#include <bsd/kernel.h>

/* The caller supplies a nonempty interval in a window of up to 64 pages. */
static inline uint64_t k_vm_page_mask(size_t first, size_t pages) {
    return (UINT64_MAX >> (64 - pages)) << first;
}

static inline uint64_t k_vm_find_range(uint64_t occupied, uint64_t base,
                                     size_t window_pages, size_t pages, uint64_t alignment) {
    for (size_t i = 0; i + pages <= window_pages; ++i) {
        uint64_t address = base + i * K_PAGE_SIZE;
        if (!(address & (alignment - 1)) && !(occupied & k_vm_page_mask(i, pages))) return address;
    }
    return 0;
}
#endif
