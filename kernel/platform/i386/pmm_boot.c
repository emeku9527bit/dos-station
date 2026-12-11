/* SPDX-License-Identifier: BSD-2-Clause */
#include "boot_info.h"
#include "pmm_boot.h"
#include <string.h>
#ifdef K32_PAGING
#include "vm32.h"
#endif
#include "../../core/src/shared_consumer.h"
#ifdef K32_RELEASE_MEDIA
#include <bsd/storage.h>
#include "../../../third_party/tinf/tinf.h"
extern unsigned char __stack_top[];
static struct k_block boot_disk;

struct k_block *k32_boot_disk(void)
{
    return &boot_disk;
}

static int prepare_boot_disk(struct k_pmm *pmm)
{
    /* Match the conventional-memory window admitted by boot_apps.inc. */
    enum { app_prefix_limit = 640 };
    const uint32_t *header = (const void *)0x6200;
    const uint32_t sectors = header[1], total = header[2];
    if (header[0] != 0x5641334bu || !sectors || sectors > app_prefix_limit || total != 4480)
        return K_EINVAL;
    const size_t prefix = sectors * 512u, bytes = total * 512u;
    const size_t pages = bytes / K_PAGE_SIZE;
    uint64_t address;
    int error = k_pages_alloc(pmm, pages, &address);
    if (error) return error;
    unsigned char *data = (void *)(uintptr_t)address;
    const uint32_t *staged = (const void *)__stack_top;
    size_t copied = prefix;
    if (staged[0] == 0x315a334bu) { /* K3Z1, raw DEFLATE */
        const unsigned raw = staged[1], compressed = staged[2];
        unsigned actual = raw;
        if (!raw || raw > bytes || raw % 512 || !compressed || compressed > prefix - 12 ||
            tinf_uncompress(data, &actual, staged + 3, compressed) != TINF_OK || actual != raw)
            error = K_EINVAL;
        copied = raw;
    } else {
        memcpy(data, staged, prefix);
    }
    if (!error) {
        memset(data + copied, 0, bytes - copied);
        error = k_boot_volume_init(&boot_disk, data, bytes);
    }
    if (error && k_pages_free(pmm, address, pages)) return K_EFAULT;
    return error;
}
#endif

_Static_assert(sizeof(struct k_pmm) == 262164 && offsetof(struct k_pmm, runs) == 20,
               "i386 PMM metadata layout");
_Static_assert(_Alignof(struct k_pmm) == 4, "i386 PMM metadata alignment");
_Static_assert(K_PAGE_SIZE % _Alignof(struct k_pmm) == 0, "page alignment covers metadata");

/* Lives past the previous read window in the PMM profile. */
static volatile uint32_t load_tail __attribute__((section(".k32_load_tail"))) = 0x504d4d32;

static bool a20_open(void)
{
    volatile uint32_t *const low = (void *)K32_A20_LOW;
    volatile uint32_t *const high = (void *)K32_A20_HIGH;
    uint32_t saved_low = *low;
    uint32_t saved_high = *high;
    *low = 0x35a4b69du;
    *high = 0xcca51af0u;
    bool open = *low == 0x35a4b69du && *high == 0xcca51af0u;
    /* If A20 is closed, both saved values came from the low word. */
    *high = saved_high;
    *low = saved_low;
    return open;
}

static void a20_port92(bool enable)
{
    uint8_t control;
    __asm__ volatile("inb $0x92,%0" : "=a"(control) :: "memory");
    /* Never assert the fast reset bit. Preserve unrelated bits. */
    control = (uint8_t)((control & 0xfc) | (enable ? 2 : 0));
    __asm__ volatile("outb %0,$0x92" :: "a"(control) : "memory");
}

static bool verify_a20(const struct k_boot_info *info, const struct k_hal *hal)
{
    if (k32_bios_layout(info, K32_A20_LOW, K32_A20_LOW + K_PAGE_SIZE) ||
        k32_bios_layout(info, K32_A20_HIGH, K32_A20_HIGH + K_PAGE_SIZE))
        return false;
#if K32_PMM_TEST == 1
    a20_port92(false);
#endif
    bool initial = a20_open();
#if K32_PMM_TEST == 1
    if (initial) return false;
#endif
    if (!initial) {
        k_log(hal, "K32 A20 initial=closed\n");
        a20_port92(true);
        if (!a20_open()) return false;
    }
    k_log(hal, initial ? "K32 A20 verified initial=open\n" : "K32 A20 verified port92\n");
    return true;
}

static bool pattern(uint64_t address, size_t pages, uint32_t mask, bool write)
{
    volatile uint32_t *words = (void *)(uintptr_t)address;
    for (size_t i = 0; i < pages * (K_PAGE_SIZE / sizeof(*words)); ++i) {
        uint32_t expected = mask ^ (uint32_t)i;
        if (write) words[i] = expected;
        else if (words[i] != expected) return false;
    }
    return true;
}

static int exercise_pages(struct k_pmm *p, const struct k_hal *hal)
{
    uint64_t a, b, remaining, refused = UINT64_MAX;
    if (k_pages_alloc(p, 2, &a) || k_pages_alloc(p, 1, &b) ||
        a != p->base || b != a + 2 * K_PAGE_SIZE) return K_EFAULT;
    pattern(a, 2, 0x12340000u, true);
    pattern(b, 1, 0x87650000u, true);
    size_t rest = p->available;
    if (k_pages_alloc(p, rest, &remaining) || remaining != b + K_PAGE_SIZE ||
        p->available || k_pages_alloc(p, 1, &refused) != K_ENOMEM ||
        refused != UINT64_MAX || p->available ||
        !pattern(a, 2, 0x12340000u, false) ||
        !pattern(b, 1, 0x87650000u, false)) return K_EFAULT;
    if (k_pages_free(p, remaining, rest) || k_pages_free(p, b, 1) ||
        k_pages_free(p, a, 2) || p->available != p->pages) return K_EFAULT;
    k_log(hal, "K32 PMM patterns, exhaustion and recovery OK\n");
    return K_OK;
}

int k32_pmm_acceptance(struct k32_consumer *consumer, const struct k_hal *hal)
{
    if (load_tail != 0x504d4d32) {
        k_log(hal, "K32 PMM disk tail missing\n");
        return K_EFAULT;
    }
    struct k_boot_info info;
    if (k32_bios_decode((const void *)0x5000, K32_BIOS_BYTES, &info))
        return K_EINVAL;
    if (!verify_a20(&info, hal)) {
        k_log(hal, "K32 A20 verification failed\n");
        return K_EFAULT;
    }

    const struct k32_span reserved[] = {
        {K32_A20_HIGH, K32_A20_HIGH + K_PAGE_SIZE},
#if K32_PMM_TEST == 2
        /* Keep real BIOS descriptors intact. Reserve all but 32 upper pages. */
        {K32_RAM_FLOOR + 32 * K_PAGE_SIZE, K32_RAM_LIMIT},
#endif
    };
#if K32_PMM_TEST == 2
    k_log(hal, "K32 PMM test occupied suffix\n");
#endif
    struct k32_pmm_plan plan;
    int status = k32_plan_pmm(&info, reserved, sizeof(reserved) / sizeof(reserved[0]), &plan);
    if (status) return status;

    /* The validated plan yields one bounded pool. Reuse local storage for
     * the adapter after planning. The BIOS wire buffer stays intact. */
    info.range_count = 1;
    info.ranges[0] = (struct k_memory_range){plan.pool, (uint64_t)plan.pages * K_PAGE_SIZE, K_MEM_USABLE};
    info.allocation_floor = plan.pool;
    if (k_boot_validate(&info)) return K_EFAULT;
    k_log(hal, "K32 PMM plan metadata=");
    k_log_hex(hal, plan.metadata);
    k_log(hal, " pool=");
    k_log_hex(hal, plan.pool);
    k_log(hal, " pages=");
    k_log_hex(hal, plan.pages);
    k_log(hal, "\n");
    struct k_pmm *pmm = (void *)(uintptr_t)plan.metadata;
    if (k_pmm_init(pmm, &info) || pmm->pages != plan.pages || pmm->base != plan.pool)
        return K_EFAULT;
    k_log(hal, "K32 PMM initialized\n");
    if (exercise_pages(pmm, hal)) return K_EFAULT;

#ifdef K32_RELEASE_MEDIA
    status = prepare_boot_disk(pmm);
    if (status) return status;
#endif
#ifdef K32_PAGING
    status = k32_paging_acceptance(pmm, plan.metadata, hal);
    if (status) return status;
#ifdef K32_USER
    status = k32_user_acceptance(pmm, hal);
    if (status) return status;
#endif
    uint32_t baseline = pmm->available;
#else
    uint32_t baseline = plan.pages;
#endif
    uint64_t arena;
#ifdef K32_PAGING
    if (k_pages_alloc(pmm, 1, &arena)) return K_EFAULT;
    void *memory = hal->phys_to_virt(arena);
#else
    if (k_pages_alloc(pmm, 1, &arena) || arena != plan.pool) return K_EFAULT;
    void *memory = (void *)(uintptr_t)arena;
#endif
    k_log(hal, "K32 PMM arena=");
    k_log_hex(hal, arena);
    k_log(hal, "\n");
    status = k32_consumer_run(consumer, memory, K_PAGE_SIZE, hal, 5);
    if (status) return status;
    /* Successful consumer completion detached all tasks and stopped the queue. */
    memset(consumer, 0, sizeof(*consumer));
    if (k_pages_free(pmm, arena, 1) || pmm->available != baseline) return K_EFAULT;
    k_log(hal, "K32 PMM available=");
    k_log_hex(hal, pmm->available);
    k_log(hal, " restored\n");
    return K_OK;
}
