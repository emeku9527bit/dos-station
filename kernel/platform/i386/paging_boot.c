/* SPDX-License-Identifier: BSD-2-Clause */
#include "vm32.h"
#include "../x86/cpuid32.h"
#include "boot_info.h"

#define CR0_PG_WP 0x80010000u
#ifdef K32_PAE
#define CR4_PAE (1u << 5)
#define EFER_MSR UINT32_C(0xc0000080)
#define EFER_NXE (1u << 11)
#endif

static struct k32_vm boot_vm;
extern unsigned char __kernel_start[], __resident_end[], __stack_bottom[], __stack_top[];
extern unsigned char k32_idt[], k32_idt_end[];

static void *identity_pointer(uint64_t pa, size_t size)
{
    if (pa >= K32_RAM_LIMIT || size > K32_RAM_LIMIT - pa) return NULL;
    return (void *)(uintptr_t)pa;
}

static void invalidate(uint32_t va)
{
    __asm__ volatile("invlpg (%0)" :: "r"(va) : "memory");
}

int k32_hal_map(uint64_t va, uint64_t pa, uint32_t flags)
{
    return k32_vm_map(&boot_vm, va, pa, flags);
}

int k32_hal_unmap(uint64_t va, uint64_t *pa)
{
    return k32_vm_unmap(&boot_vm, va, pa);
}

void *k32_hal_phys(uint64_t pa)
{
    const struct k_pmm *p = boot_vm.pmm;
    if (!p || pa < p->base || pa - p->base >= (uint64_t)p->pages * K_PAGE_SIZE)
        return NULL;
    return identity_pointer(pa, 1);
}

#ifdef K32_USER
int k32_hal_user_start(struct k32_user_pages *pages, const void *image, size_t size, uint32_t target)
{
    return k32_vm_user_start(&boot_vm, pages, image, size, target);
}

int k32_hal_user_finish(struct k32_user_pages *pages)
{
    return k32_vm_user_finish(&boot_vm, pages);
}
#endif

#ifdef K32_ELF32
int k32_hal_elf_space_swap(struct k32_elf_space *space)
{
    uint32_t flags;
    __asm__ volatile("pushfl; popl %0" : "=r"(flags) :: "memory");
    if (flags & 0x200) return K_EBUSY;
    int error = k32_vm_elf_space_swap(&boot_vm, space);
    if (!error) __asm__ volatile("mov %0,%%cr3" :: "r"((uint32_t)boot_vm.root) : "memory");
    return error;
}

const struct k32_vm *k32_hal_elf_vm(void)
{
    return &boot_vm;
}

int k32_hal_elf_map(uint64_t va, uint64_t pa, uint32_t flags)
{
    return k32_vm_elf_map(&boot_vm, va, pa, flags);
}

int k32_hal_elf_unmap(uint64_t va, uint64_t *pa)
{
    return k32_vm_elf_unmap(&boot_vm, va, pa);
}
#ifdef K32_PAE
int k32_hal_code_alias_write(uint64_t physical, bool writable)
{
    return k32_vm_code_alias_write(&boot_vm, physical, writable);
}

void k32_hal_sync_code(void)
{
    uint32_t eax = 0, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) :: "memory");
}
#endif
#endif

static uint32_t read_cr0(void)
{
    uint32_t value;
    __asm__ volatile("mov %%cr0,%0" : "=r"(value) :: "memory");
    return value;
}

#if K32_PAGING_TEST != 3
static void enable_paging(uint32_t root)
{
    uint32_t cr0 = read_cr0() | CR0_PG_WP;
    __asm__ volatile("mov %0,%%cr3; mov %1,%%cr0; jmp 1f; 1:"
                     :: "r"(root), "r"(cr0) : "memory");
}

#endif

struct table_pointer { uint16_t limit; uint32_t base; } __attribute__((packed));
_Static_assert(sizeof(struct table_pointer) == 6, "protected-mode GDTR/IDTR size");

static bool legacy_paging_cpu(uint32_t flags)
{
    /* WP and INVLPG require 486-class or newer. Early 486s may have
     * neither CPUID nor CR4. Only read CR4 when a feature implies it. */
    if (!x86_i386_can_toggle_flag(flags, 1u << 18)) return false;
    uint32_t features = x86_i386_cpu_features(flags);
#ifdef K32_DISK
    /* PCD|PWT selects PAT entry 3 on CPUs with PAT. Earlier CPUs
       implement these legacy bits directly and cannot execute RDMSR. */
    if (features & (1u << 16)) {
        if (!(features & (1u << 5))) return false;
        uint32_t low, high;
        __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(0x277));
        if (low >> 24) return false;
    }
#endif
    if (!(features & ((1u << 3) | (1u << 6) | (1u << 13)))) return true;
    uint32_t cr4;
    __asm__ volatile("mov %%cr4,%0" : "=r"(cr4) :: "memory");
    return !(cr4 & 0xb0);
}

#ifdef K32_PAE
static bool pae_nx_cpu(uint32_t flags, uint32_t *efer_low, uint32_t *efer_high)
{
    const uint32_t required = (1u << 5) | (1u << 6); /* MSR and PAE */
    if ((x86_i386_cpu_features(flags) & required) != required) return false;
    uint32_t eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "0"(0x80000000u));
    if (eax < 0x80000001u) return false;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "0"(0x80000001u));
    if (!(edx & (1u << 20))) return false;
    __asm__ volatile("rdmsr" : "=a"(*efer_low), "=d"(*efer_high) : "c"(EFER_MSR));
    return !(*efer_low & ((1u << 8) | (1u << 10))); /* LME and LMA */
}

static __attribute__((noinline)) void k32_enable_pae(uint32_t efer_low, uint32_t efer_high)
{
    uint32_t cr4;
    __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
    __asm__ volatile("mov %0,%%cr4" :: "r"(cr4 | CR4_PAE) : "memory");
    __asm__ volatile("wrmsr" :: "c"(EFER_MSR), "a"(efer_low | EFER_NXE), "d"(efer_high) : "memory");
}
#endif

static int install(struct k_pmm *pmm, uint64_t metadata, const struct k_hal *hal)
{
    struct table_pointer gdt, idt;
    uintptr_t sp;
    uint32_t flags;
    __asm__ volatile("sgdt %0; sidt %1" : "=m"(gdt), "=m"(idt));
    __asm__ volatile("mov %%esp,%0; pushfl; popl %1" : "=r"(sp), "=r"(flags));
    uintptr_t kernel_end = (uintptr_t)__resident_end;
    if ((flags & 0x200) || (read_cr0() & 0x80000001u) != 1 ||
        gdt.base < 0x8000 || (uint64_t)gdt.base + gdt.limit + 1 > 0x9000 ||
        idt.base != (uintptr_t)k32_idt || (uint64_t)idt.base + idt.limit + 1 != (uintptr_t)k32_idt_end ||
        idt.base < (uintptr_t)__kernel_start || (uintptr_t)k32_idt_end > kernel_end ||
        sp < (uintptr_t)__stack_bottom || sp >= (uintptr_t)__stack_top)
        return K_EFAULT;

    if (!legacy_paging_cpu(flags)) {
        k_log(hal, "K32 PAGING unsupported CPU mode\n");
        return K_EFAULT;
    }
#ifdef K32_PAE
    uint32_t efer_low, efer_high;
    if (!pae_nx_cpu(flags, &efer_low, &efer_high)) {
        k_log(hal, "K32 PAGING PAE/NX unavailable\n");
        return K_ENOSYS;
    }
#endif
    /* The boot checks already validated the low loader envelope against E820.
     * Map only the resident kernel and the stack within that envelope. */
    const struct k32_span low[] = {
        {0x5000, 0x6000}, {0x8000, 0x9000},
        {(uintptr_t)__kernel_start, (kernel_end + K_PAGE_SIZE - 1) & ~(uintptr_t)(K_PAGE_SIZE - 1)},
        {(uintptr_t)__stack_bottom, (uintptr_t)__stack_top},
    };

#if K32_PAGING_TEST == 3
    uint64_t held;
    uint32_t before = pmm->available;
    if (before < 2 || k_pages_alloc(pmm, before - 1, &held)) return K_EFAULT;
    int status = k32_vm_prepare(&boot_vm, pmm, metadata, low, sizeof(low) / sizeof(low[0]),
                                identity_pointer, invalidate);
    if (status != K_ENOMEM || pmm->available != 1 || boot_vm.pmm ||
        k_pages_free(pmm, held, before - 1) || pmm->available != before ||
        (read_cr0() & 0x80000000u)) return K_EFAULT;
    k_log(hal, "K32 PAGING ENOMEM rollback complete PG=0\n");
    return K_ENOMEM;
#else
    int status = k32_vm_prepare(&boot_vm, pmm, metadata, low, sizeof(low) / sizeof(low[0]),
                                identity_pointer, invalidate);
    if (status) return status;
#ifdef K32_PAE
    k32_enable_pae(efer_low, efer_high);
#endif
    enable_paging((uint32_t)boot_vm.root);
    uint32_t cr3;
    __asm__ volatile("mov %%cr3,%0" : "=r"(cr3));
    if ((read_cr0() & CR0_PG_WP) != CR0_PG_WP || cr3 != boot_vm.root) return K_EFAULT;
#ifdef K32_PAE
    __asm__ volatile("rdmsr" : "=a"(efer_low), "=d"(efer_high) : "c"(EFER_MSR));
    if (!(efer_low & EFER_NXE)) return K_EFAULT;
    k_log(hal, "K32 PAGING mode=PAE NX\n");
#endif
    k_log(hal, "K32 PAGING enabled root=");
    k_log_hex(hal, cr3);
    k_log(hal, " tables=");
    k_log_hex(hal, boot_vm.tables);
    k_log(hal, " reserved=");
    k_log_hex(hal, boot_vm.table_pages + K32_VM_ROOT_PAGES);
    k_log(hal, "\n");
    return K_OK;
#endif
}

#if K32_PAGING_TEST == 1 || K32_PAGING_TEST == 2
extern void k32_page_fault_probe(uint32_t address);
#endif

int k32_paging_acceptance(struct k_pmm *pmm, uint64_t metadata, const struct k_hal *hal)
{
    int status = install(pmm, metadata, hal);
    if (status) return status;
#if K32_PAGING_TEST == 0 || K32_PAGING_TEST == 3
    uint32_t baseline = pmm->available;
#endif
    uint64_t a, b, old;
    if (k_pages_alloc(pmm, 1, &a)) return K_ENOMEM;
    if (k_pages_alloc(pmm, 1, &b)) {
        return k_pages_free(pmm, a, 1) ? K_EFAULT : K_ENOMEM;
    }
    volatile uint32_t *first = hal->phys_to_virt(a), *second = hal->phys_to_virt(b);
    volatile uint32_t *alias = (void *)(uintptr_t)K32_VM_BASE;
    if (!first || !second) return K_EFAULT;
    *first = 0x1234abcdu;
    *second = 0x4567def0u;
    if (hal->map_page(K32_VM_BASE, a, K_VM_WRITE) || *alias != *first)
        return K_EFAULT;
    *alias = 0x5ad09761u;
    if (*first != 0x5ad09761u || *second != 0x4567def0u ||
        hal->unmap_page(K32_VM_BASE, &old) || old != a) return K_EFAULT;
#if K32_PAGING_TEST == 1
    k_log(hal, "K32 PAGING probe unmapped read\n");
    k32_page_fault_probe((uint32_t)K32_VM_BASE);
    return K_EFAULT;
#else
    if (hal->map_page(K32_VM_BASE, b, 0) || *alias != 0x4567def0u)
        return K_EFAULT;
#if K32_PAGING_TEST == 2
    k_log(hal, "K32 PAGING probe read-only write\n");
    k32_page_fault_probe((uint32_t)K32_VM_BASE);
    return K_EFAULT;
#else
    if (hal->unmap_page(K32_VM_BASE, &old) || old != b ||
        hal->map_page(K32_VM_BASE, b, K_VM_WRITE)) return K_EFAULT;
    *alias = 0x81e26b4du;
    if (*second != 0x81e26b4du || *first != 0x5ad09761u ||
        hal->unmap_page(K32_VM_BASE, &old) || old != b ||
        k_pages_free(pmm, a, 1) || k_pages_free(pmm, b, 1) ||
        pmm->available != baseline) return K_EFAULT;
    k_log(hal, "K32 PAGING remap and baseline restored\n");
    return K_OK;
#endif
#endif
}
