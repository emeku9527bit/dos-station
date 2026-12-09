/* SPDX-License-Identifier: BSD-2-Clause */
#include "pmm_boot.h"

static void consider(uint64_t start, uint64_t end, struct k32_pmm_plan *best)
{
    /* Callers clip end to 4 GiB and supply start <= end. */
    start = (start + K_PAGE_SIZE - 1) & ~(uint64_t)(K_PAGE_SIZE - 1);
    end &= ~(uint64_t)(K_PAGE_SIZE - 1);
    if (start >= end) return;
    uint64_t pages = (end - start) / K_PAGE_SIZE;
    if (pages < K32_PMM_META_PAGES + K32_PMM_MIN_PAGES) return;

    pages -= K32_PMM_META_PAGES;
    if (pages > K_MAX_PAGES) pages = K_MAX_PAGES;
    if (pages > best->pages || (pages == best->pages && start < best->metadata)) {
        best->metadata = start;
        best->pool = start + K32_PMM_META_PAGES * K_PAGE_SIZE;
        best->pages = (uint32_t)pages;
    }
}

int k32_plan_pmm(const struct k_boot_info *info, const struct k32_span *occupied,
                size_t count, struct k32_pmm_plan *result)
{
    if (!result || count > K_MAX_RANGES || (count && !occupied)) return K_EINVAL;
    int error = k_boot_validate(info);
    if (error) return error;
    for (size_t i = 0; i < count; ++i)
        if (occupied[i].start >= occupied[i].end) return K_EINVAL;

    struct k32_pmm_plan best = {0};
    for (uint32_t i = 0; i < info->range_count; ++i) {
        const struct k_memory_range *r = &info->ranges[i];
        if (r->type != K_MEM_USABLE) continue;
        uint64_t start = r->base < K32_RAM_FLOOR ? K32_RAM_FLOOR : r->base;
        uint64_t end = r->base + r->length;
        if (end > K32_RAM_LIMIT) end = K32_RAM_LIMIT;

        /* Find the next occupied boundary without allocating or sorting.
         * Each pass crosses an occupied end or finishes this E820 range. */
        while (start < end) {
            uint64_t next = end, resume = end;
            for (size_t j = 0; j < count; ++j) {
                const struct k32_span *s = &occupied[j];
                if (s->end <= start || s->start >= end) continue;
                uint64_t boundary = s->start < start ? start : s->start;
                if (boundary < next || (boundary == next && s->end > resume)) {
                    next = boundary;
                    resume = s->end;
                }
            }
            consider(start, next, &best);
            start = resume;
        }
    }
    if (!best.pages) return K_ENOMEM;
    *result = best;
    return K_OK;
}
