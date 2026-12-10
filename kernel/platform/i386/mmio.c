/* SPDX-License-Identifier: BSD-2-Clause */
#include "mmio.h"
#include "boot_info.h"
#include "native32.h"
#include "../x86/ahci.h"
#include "../x86/mmio_range.h"
#include <string.h>

#define MMIO_BASE 0xd0000000u
#define MMIO_LIMIT (UINT64_C(1) << 32)
#ifdef K32_VBE
#define MMIO_PAGES K32_WINDOW_ENTRIES
#else
#define MMIO_PAGES X86_MMIO_PAGES
#endif
enum { PDE_FLAGS = 3, PTE_FLAGS = 0x1b, ACCESSED = 0x20, DIRTY = 0x40,
       MMIO_TABLES = (MMIO_PAGES + K32_PTE_ENTRIES - 1) / K32_PTE_ENTRIES };
_Static_assert(K_PAGE_SIZE == 4096 && MMIO_PAGES <= K32_VM_ENTRIES &&
               (MMIO_BASE & ((1u << K32_PDE_SHIFT) - 1)) == 0, "i386 MMIO page-table layout");

static k32_page_entry *mmio_table;
static uint32_t mmio_table_physical;
static struct x86_mmio_window mmio_window;

static int check_ram(const struct x86_mmio_range *range)
{
    struct k_boot_info info;
    int error = k32_bios_decode((const void *)0x5000, K32_BIOS_BYTES, &info);
    if (error) return error;
    const uint64_t end = range->base + range->pages * K_PAGE_SIZE;
    for (size_t i = 0; i < info.range_count; ++i) {
        const struct k_memory_range *ram = &info.ranges[i];
        if (ram->type == K_MEM_USABLE && range->base < ram->base + ram->length && ram->base < end)
            return K_EBUSY;
    }
    return K_OK;
}

static int allocate_tables(const struct k32_vm *vm)
{
    uint64_t physical;
    int status = k_pages_alloc(vm->pmm, MMIO_TABLES, &physical);
    if (status) return status;
    void *table = vm->resolve(physical, MMIO_TABLES * K_PAGE_SIZE);
    if (!table || physical > UINT32_MAX) {
        status = k_pages_free(vm->pmm, physical, MMIO_TABLES);
        return status ? status : K_EFAULT;
    }
    memset(table, 0, MMIO_TABLES * K_PAGE_SIZE);
    mmio_table = table;
    mmio_table_physical = (uint32_t)physical;
    return K_OK;
}

/* Keep the MMIO tables in the managed pool for the kernel's lifetime.
 * Serialize the plan and commit against interrupt-driven users on this CPU. */
int k32_mmio_map(uint64_t address, size_t length, volatile void **out)
{
    if (!out) return K_EINVAL;
    *out = NULL;
    const struct k32_vm *vm = k32_hal_elf_vm();
    if (!vm || !vm->directory || !vm->invalidate || !vm->pmm || !vm->resolve) return K_ENOSYS;
    uint32_t flags;
    __asm__ volatile("pushfl; popl %0; cli" : "=r"(flags) :: "memory");
    struct x86_mmio_plan plan;
    int error = x86_mmio_prepare(&mmio_window, MMIO_PAGES, MMIO_LIMIT, address, length, &plan);
    if (error) goto done;

    k32_page_entry *directory = &vm->directory[MMIO_BASE >> K32_PDE_SHIFT];
    const uint32_t entry = mmio_table_physical | PDE_FLAGS;
    for (size_t i = 0; i < MMIO_TABLES; ++i) {
        k32_page_bits expected = mmio_window.count ? entry + i * K_PAGE_SIZE : 0;
        k32_page_bits hardware = mmio_window.count ? ACCESSED : 0;
        if ((k32_page_read(&directory[i]) & ~hardware) != expected) {
            error = K_EBUSY;
            goto done;
        }
    }
    const struct x86_mmio_range *range = &plan.range;
    const uint32_t va = MMIO_BASE + range->first * K_PAGE_SIZE;
    if (!plan.existing) {
        error = check_ram(range);
        if (error) goto done;
    }
    if (!mmio_table) {
        error = allocate_tables(vm);
        if (error) goto done;
    }
    const k32_page_bits hardware_flags = plan.existing ? ACCESSED | DIRTY : 0;
    for (size_t i = 0; i < range->pages; ++i) {
        k32_page_bits current = k32_page_read(&mmio_table[range->first + i]);
        k32_page_bits expected = plan.existing
            ? (uint32_t)(range->base + i * K_PAGE_SIZE) | PTE_FLAGS | K32_PTE_NX : 0;
        if ((current & ~hardware_flags) != expected) {
            error = K_EFAULT;
            goto done;
        }
    }
    if (!plan.existing) {
        for (size_t i = 0; i < range->pages; ++i)
            k32_page_write(&mmio_table[range->first + i],
                            (uint32_t)(range->base + i * K_PAGE_SIZE) | PTE_FLAGS | K32_PTE_NX);
        if (!mmio_window.count)
            for (size_t i = 0; i < MMIO_TABLES; ++i)
                k32_page_write(&directory[i], (mmio_table_physical + i * K_PAGE_SIZE) | PDE_FLAGS);
        for (size_t i = 0; i < range->pages; ++i) vm->invalidate(va + i * K_PAGE_SIZE);
        mmio_window.ranges[mmio_window.count++] = *range;
        mmio_window.used += range->pages;
    }
    *out = (volatile void *)(uintptr_t)(va + range->offset);
done:
    if (flags & 0x200u) __asm__ volatile("sti" ::: "memory");
    return error;
}

int x86_device_mmio_map(uint64_t address, size_t length, volatile void **out)
{
    return k32_mmio_map(address, length, out);
}

#ifdef K32_MMIO_TEST
static uint32_t pci_read(uint32_t selector)
{
    bsd_out32(0xcf8, selector);
    return bsd_in32(0xcfc);
}

int k32_mmio_probe(const struct k_pmm *pmm, const struct k_hal *hal)
{
    uint32_t device = 0;
    for (uint32_t selector = 0x80000000u; selector < 0x81000000u; selector += 0x100u) {
        if (pci_read(selector) == 0x000d1b36u) {
            device = selector;
            break;
        }
    }
    if (!device || (pci_read(device + 8) >> 8) != 0x0c0330u || mmio_window.count != 1)
        return K_ENODEV;
    uint32_t bar = pci_read(device + 0x10);
    if ((bar & 7u) && (bar & 7u) != 4u) return K_ENOSYS;
    uint64_t xhci_address = bar & ~15u;
    if (bar & 4u) xhci_address |= (uint64_t)pci_read(device + 0x14) << 32;

    const struct x86_mmio_range first = mmio_window.ranges[0];
    volatile void *ahci, *xhci, *again;
    uint32_t pages = pmm->available;
    if (k32_mmio_map(first.base + first.offset, first.length, &ahci)) return K_EFAULT;
    uint32_t ahci_cap = *(volatile uint32_t *)ahci;
    if (k32_mmio_map(xhci_address, K_PAGE_SIZE, &xhci) || ahci == xhci ||
        k32_mmio_map(xhci_address, K_PAGE_SIZE, &again) || again != xhci ||
        k32_mmio_map(xhci_address + 4, 4, &again) != K_EBUSY || again ||
        k32_mmio_map(pmm->base, 4, &again) != K_EBUSY || again ||
        k32_mmio_map(UINT32_MAX, 2, &again) != K_ERANGE || again ||
        mmio_window.count != 2 || pmm->available != pages)
        return K_EFAULT;
    for (size_t i = 0; i < mmio_window.used; ++i)
        if ((k32_page_read(&mmio_table[i]) & (0x9fu | K32_PTE_NX)) != (PTE_FLAGS | K32_PTE_NX))
            return K_EFAULT;

    uint32_t command = pci_read(device + 4) & 0xffffu;
    bsd_out32(0xcf8, device + 4);
    bsd_out32(0xcfc, (command | 2u) & ~4u);
    uint32_t xhci_cap = *(volatile uint32_t *)xhci;
    bsd_out32(0xcf8, device + 4);
    bsd_out32(0xcfc, command & ~4u);
    if ((xhci_cap & 0xffu) < 0x20u || xhci_cap >> 16 < 0x100u ||
        xhci_cap >> 16 >= 0x200u || *(volatile uint32_t *)ahci != ahci_cap)
        return K_EFAULT;
    k_log(hal, "K32 MMIO AHCI=");
    k_log_hex(hal, ahci_cap);
    k_log(hal, " xHCI=");
    k_log_hex(hal, xhci_cap);
    k_log(hal, " xHCI BAR=");
    k_log_hex(hal, xhci_address);
    k_log(hal, "\nK32 MMIO TWO CONTROLLERS OK\n");
    return K_OK;
}
#endif
