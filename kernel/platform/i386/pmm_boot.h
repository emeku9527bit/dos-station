/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_PMM_BOOT_H
#define K32_PMM_BOOT_H
#include <bsd/kernel.h>

#define K32_RAM_FLOOR UINT64_C(0x100000)
#define K32_RAM_LIMIT UINT64_C(0x100000000)
#ifdef K32_RELEASE_MEDIA
struct k_block *k32_boot_disk(void);
#endif
#define K32_A20_LOW 0x6000u
#define K32_A20_HIGH (0x100000u + K32_A20_LOW)
#define K32_PMM_MIN_PAGES 4u
#define K32_PMM_META_PAGES ((sizeof(struct k_pmm) + K_PAGE_SIZE - 1) / K_PAGE_SIZE)

struct k32_span { uint64_t start, end; };
struct k32_pmm_plan {
    uint64_t metadata, pool;
    uint32_t pages;
};

int k32_plan_pmm(const struct k_boot_info *info, const struct k32_span *occupied,
                size_t count, struct k32_pmm_plan *result);
struct k32_consumer;
int k32_pmm_acceptance(struct k32_consumer *consumer, const struct k_hal *hal);
#endif
