/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_PAGING32_H
#define K32_PAGING32_H
#include <bsd/kernel.h>

#ifdef K32_PAE
typedef struct { uint32_t low, high; } k32_page_entry;
typedef uint64_t k32_page_bits;
#define K32_PDE_SHIFT 21u
#define K32_PTE_NX (UINT64_C(1) << 63)
#define K32_VM_ROOT_PAGES 5u
#else
typedef uint32_t k32_page_entry, k32_page_bits;
#define K32_PDE_SHIFT 22u
#define K32_PTE_NX UINT32_C(0)
#define K32_VM_ROOT_PAGES 1u
#endif
enum { K32_PTE_ENTRIES = K_PAGE_SIZE / sizeof(k32_page_entry) };

static inline k32_page_bits k32_page_read(const volatile k32_page_entry *entry)
{
#ifdef K32_PAE
    return ((uint64_t)entry->high << 32) | entry->low;
#else
    return *entry;
#endif
}

static inline void k32_page_write(volatile k32_page_entry *entry, k32_page_bits bits)
{
#ifdef K32_PAE
    /* Clear Present before changing the high half. Active edits run
     * with interrupts off and flush before returning to userspace. */
    entry->low = 0;
    entry->high = (uint32_t)(bits >> 32);
    entry->low = (uint32_t)bits;
#else
    *entry = bits;
#endif
}
#endif
