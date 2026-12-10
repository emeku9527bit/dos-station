/* SPDX-License-Identifier: BSD-2-Clause */
#include "vm32.h"
#include <string.h>

enum { PRESENT = 1, WRITABLE = 2, USER = 4, ACCESSED = 32, DIRTY = 64 };
#ifdef K32_PAE
enum { DIR_PAGES = 4, DIR_OFFSET = 1 };
#else
enum { DIR_PAGES = 1, DIR_OFFSET = 0 };
#endif
enum { ROOT_PAGES = DIR_OFFSET + DIR_PAGES,
       WINDOW_TABLES = K32_VM_ENTRIES / K32_PTE_ENTRIES };
#define FRAME_MASK UINT32_C(0xfffff000)

_Static_assert((UINT32_MAX >> K32_PDE_SHIFT) + 1 == DIR_PAGES * K32_PTE_ENTRIES &&
               WINDOW_TABLES * K32_PTE_ENTRIES == K32_VM_ENTRIES &&
               ROOT_PAGES == K32_VM_ROOT_PAGES, "paging structure widths");

static k32_page_bits leaf_bits(uint32_t address, uint32_t flags)
{
    return address | PRESENT | (flags & K_VM_WRITE ? WRITABLE : 0) |
           (flags & K_VM_USER ? USER : 0) | (flags & K_VM_EXEC ? 0 : K32_PTE_NX);
}

static bool aligned(uint64_t address)
{
    return !(address & (K_PAGE_SIZE - 1));
}

static uint64_t pool_end(const struct k_pmm *pmm)
{
    return pmm->base + (uint64_t)pmm->pages * K_PAGE_SIZE;
}

static void identity(const struct k32_vm *vm, k32_page_entry *tables,
                     uint64_t start, uint64_t end, uint32_t flags)
{
    for (uint64_t at = start; at < end; at += K_PAGE_SIZE) {
        uint32_t entry = (uint32_t)k32_page_read(&vm->directory[at >> K32_PDE_SHIFT]);
        size_t slot = ((entry & FRAME_MASK) - vm->tables) / K_PAGE_SIZE;
        k32_page_write(&tables[slot * K32_PTE_ENTRIES + ((at / K_PAGE_SIZE) % K32_PTE_ENTRIES)],
                    leaf_bits((uint32_t)at, flags));
    }
}

static void link_window(struct k32_vm *vm, uint32_t physical)
{
    k32_page_bits access = PRESENT | WRITABLE;
#ifdef K32_USER
    access |= USER;
#endif
    for (unsigned i = 0; i < WINDOW_TABLES; ++i)
        k32_page_write(&vm->directory[(K32_VM_BASE >> K32_PDE_SHIFT) + i],
                    (physical + i * K_PAGE_SIZE) | access);
}

int k32_vm_prepare(struct k32_vm *vm, struct k_pmm *pmm, uint64_t metadata,
                   const struct k32_span *low, size_t count,
                   void *(*resolve)(uint64_t, size_t), void (*invalidate)(uint32_t))
{
    if (!vm || vm->pmm || !pmm || !resolve || !invalidate || !low || !count ||
        !aligned(metadata) || metadata < K32_RAM_FLOOR ||
        metadata >= K32_RAM_LIMIT || pmm->base != metadata + K32_PMM_META_PAGES * K_PAGE_SIZE ||
        !pmm->pages || pmm->pages > K_MAX_PAGES || pool_end(pmm) > K32_RAM_LIMIT)
        return K_EINVAL;
    const uint64_t end = pool_end(pmm);
    if (metadata < K32_VM_BASE + K32_VM_SIZE && end > K32_VM_BASE)
        return K_EINVAL;
    for (size_t i = 0; i < count; ++i)
        if (low[i].start < K_PAGE_SIZE || low[i].end > K32_RAM_FLOOR ||
            low[i].start >= low[i].end || !aligned(low[i].start) || !aligned(low[i].end))
            return K_EINVAL;

    const unsigned first = (unsigned)(metadata >> K32_PDE_SHIFT);
    const unsigned last = (unsigned)((end - 1) >> K32_PDE_SHIFT);
    /* One table for low addresses, plus the remaining managed range
     * and the virtual window. */
    unsigned upper = first ? first : 1;
    unsigned table_pages = 1 + WINDOW_TABLES + (last >= upper ? last - upper + 1 : 0);
    struct k32_vm ready = {.pmm = pmm, .table_pages = table_pages, .invalidate = invalidate};
#ifdef K32_USER
    ready.resolve = resolve;
#endif
    int status = k_pages_alloc(pmm, ROOT_PAGES, &ready.root);
    if (status) return status;
    status = k_pages_alloc(pmm, table_pages, &ready.tables);
    if (status) goto release_root;
    /* The bootstrap must also leave the two consumer probe pages free. */
    if (pmm->available < 2) {
        status = K_ENOMEM;
        goto release_tables;
    }

    unsigned char *root = resolve(ready.root, ROOT_PAGES * K_PAGE_SIZE);
    k32_page_entry *tables = resolve(ready.tables, table_pages * K_PAGE_SIZE);
    if (!root || !tables) {
        status = K_EFAULT;
        goto release_tables;
    }
    memset(root, 0, ROOT_PAGES * K_PAGE_SIZE);
    memset(tables, 0, table_pages * K_PAGE_SIZE);
    ready.directory = (void *)(root + DIR_OFFSET * K_PAGE_SIZE);
#ifdef K32_PAE
    k32_page_entry *pdpt = (void *)root;
    for (unsigned i = 0; i < DIR_PAGES; ++i)
        k32_page_write(&pdpt[i], (ready.root + (DIR_OFFSET + i) * K_PAGE_SIZE) | PRESENT);
#endif
    k32_page_write(&ready.directory[0], (uint32_t)ready.tables | PRESENT | WRITABLE);
    unsigned slot = 1;
    for (unsigned i = upper; i <= last; ++i)
        k32_page_write(&ready.directory[i], ((uint32_t)ready.tables + slot++ * K_PAGE_SIZE) | PRESENT | WRITABLE);
    link_window(&ready, (uint32_t)ready.tables + slot * K_PAGE_SIZE);
    ready.window = tables + slot * K32_PTE_ENTRIES;
#ifdef K32_ELF32
    ready.window_pa = (uint32_t)ready.tables + slot * K_PAGE_SIZE;
#endif

    for (size_t i = 0; i < count; ++i)
        identity(&ready, tables, low[i].start, low[i].end, K_VM_WRITE | K_VM_EXEC);
    identity(&ready, tables, metadata, end, K_VM_WRITE);
    *vm = ready;
    return K_OK;

release_tables:
    if (k_pages_free(pmm, ready.tables, table_pages)) status = K_EFAULT;
release_root:
    if (k_pages_free(pmm, ready.root, ROOT_PAGES)) status = K_EFAULT;
    return status;
}

static bool window_va(const struct k32_vm *vm, uint64_t va)
{
#if defined(K32_ELF32)
    const uint64_t end = K32_ELF_BASE;
#elif defined(K32_USER)
    const uint64_t end = K32_USER_CODE;
#else
    const uint64_t end = K32_VM_BASE + K32_VM_SIZE;
#endif
    return vm && vm->window && va >= K32_VM_BASE && va < end && aligned(va);
}

static bool data_page(const struct k32_vm *vm, uint64_t pa)
{
#ifdef K32_ELF32
    if (pa >= vm->window_pa && pa - vm->window_pa < WINDOW_TABLES * K_PAGE_SIZE)
        return false;
#endif
    return aligned(pa) && pa >= vm->pmm->base && pa < pool_end(vm->pmm) &&
           (pa < vm->root || pa - vm->root >= ROOT_PAGES * K_PAGE_SIZE) &&
           (pa < vm->tables || pa - vm->tables >= vm->table_pages * K_PAGE_SIZE);
}

#ifdef K32_PAE
static k32_page_entry *identity_slot(const struct k32_vm *vm, uint32_t pa);
#endif

static int map_owned(struct k32_vm *vm, uint64_t va, uint64_t pa, uint32_t flags)
{
    if (!data_page(vm, pa)) return K_EINVAL;
    size_t index = (size_t)((pa - vm->pmm->base) / K_PAGE_SIZE);
    if (!vm->pmm->runs[index] || ((flags & K_VM_USER) && vm->pmm->runs[index] != 1))
        return K_EINVAL;
#ifdef K32_USER
    if (vm->user_first && pa >= vm->user_first && pa < vm->user_first + 3 * K_PAGE_SIZE)
        return K_EINVAL;
#endif
#ifdef K32_PAE
    if (flags & K_VM_WRITE) {
        const k32_page_entry *identity = identity_slot(vm, (uint32_t)pa);
        if (!identity || !(k32_page_read(identity) & WRITABLE)) return K_EBUSY;
    }
#endif
    k32_page_entry *pte = &vm->window[(va - K32_VM_BASE) / K_PAGE_SIZE];
    if (k32_page_read(pte) & PRESENT) return K_EBUSY;
    k32_page_write(pte, leaf_bits((uint32_t)pa, flags));
    vm->invalidate((uint32_t)va);
    return K_OK;
}

int k32_vm_map(struct k32_vm *vm, uint64_t va, uint64_t pa, uint32_t flags)
{
    if (!window_va(vm, va) || (flags & ~K_VM_WRITE)) return K_EINVAL;
    return map_owned(vm, va, pa, flags);
}

static int unmap_owned(struct k32_vm *vm, uint64_t va, uint64_t *pa, unsigned access)
{
    if (!pa) return K_EINVAL;
    k32_page_entry *pte = &vm->window[(va - K32_VM_BASE) / K_PAGE_SIZE];
    k32_page_bits entry = k32_page_read(pte);
    if (!(entry & PRESENT)) return K_ENOENT;
    if ((entry & USER) != access) return K_EFAULT;
    k32_page_write(pte, 0);
    vm->invalidate((uint32_t)va);
    *pa = entry & FRAME_MASK;
    return K_OK;
}

int k32_vm_unmap(struct k32_vm *vm, uint64_t va, uint64_t *pa)
{
    if (!window_va(vm, va)) return K_EINVAL;
    return unmap_owned(vm, va, pa, 0);
}

#ifdef K32_USER
static const uint32_t user_va[] = {K32_USER_CODE, K32_USER_DATA, K32_USER_STACK};

static uint32_t boot_window(const struct k32_vm *vm)
{
    return (uint32_t)vm->tables + (vm->table_pages - WINDOW_TABLES) * K_PAGE_SIZE;
}

static bool user_window_ready(const struct k32_vm *vm)
{
    if (!vm->directory || !vm->window || vm->table_pages < WINDOW_TABLES) return false;
#ifdef K32_ELF32
    const uint32_t physical = vm->window_pa;
#else
    const uint32_t physical = boot_window(vm);
#endif
    for (unsigned i = 0; i < WINDOW_TABLES; ++i) {
        k32_page_bits entry = k32_page_read(&vm->directory[(K32_VM_BASE >> K32_PDE_SHIFT) + i]);
        if ((entry & ~(k32_page_bits)ACCESSED) != ((physical + i * K_PAGE_SIZE) | PRESENT | WRITABLE | USER))
            return false;
    }
    return true;
}

static k32_page_entry *user_slot(const struct k32_vm *vm, uint32_t va)
{
    return &vm->window[(va - K32_VM_BASE) / K_PAGE_SIZE];
}

#ifdef K32_ELF32
enum { SUPERVISOR_SLOTS = (K32_ELF_BASE - K32_VM_BASE) / K_PAGE_SIZE };
_Static_assert((K32_ELF_BASE - K32_VM_BASE) % K_PAGE_SIZE == 0 &&
               SUPERVISOR_SLOTS < K32_VM_ENTRIES, "ELF32 window partition");

static bool elf_space_valid(const struct k32_vm *vm, const struct k32_elf_space *space)
{
    if (!space->window || space->physical == vm->window_pa ||
        space->elf_pages > K_IMAGE_MAX_PAGES)
        return false;
    if (space->physical != boot_window(vm)) {
        for (unsigned i = 0; i < WINDOW_TABLES; ++i)
            if (!data_page(vm, space->physical + (uint64_t)i * K_PAGE_SIZE)) return false;
        if (vm->pmm->runs[(space->physical - vm->pmm->base) / K_PAGE_SIZE] != WINDOW_TABLES)
            return false;
    }
    return space->window == vm->resolve(space->physical, WINDOW_TABLES * K_PAGE_SIZE);
}

int k32_vm_elf_space_create(const struct k32_vm *vm, struct k32_elf_space *space)
{
    if (!vm || !vm->pmm || !vm->resolve || !space || !user_window_ready(vm) ||
        space->window || space->physical || space->elf_pages)
        return K_EINVAL;
    uint64_t physical;
    int error = k_pages_alloc(vm->pmm, WINDOW_TABLES, &physical);
    if (error) return error;
    k32_page_entry *window = vm->resolve(physical, WINDOW_TABLES * K_PAGE_SIZE);
    if (!window)
        return k_pages_free(vm->pmm, physical, WINDOW_TABLES) ? K32_VM_CORRUPT : K_EFAULT;
    memset(window, 0, WINDOW_TABLES * K_PAGE_SIZE);
    *space = (struct k32_elf_space){.window = window, .physical = (uint32_t)physical};
    return K_OK;
}

/* Hardware callers replace CR3 after success, before they use the new window. */
int k32_vm_elf_space_swap(struct k32_vm *vm, struct k32_elf_space *space)
{
    if (!vm || !vm->pmm || !vm->resolve || !space || vm->user_first || !user_window_ready(vm) ||
        !elf_space_valid(vm, space))
        return K_EINVAL;
    for (size_t i = 0; i < SUPERVISOR_SLOTS; ++i)
        if (k32_page_read(&vm->window[i]) & USER) return K32_VM_CORRUPT;
    memcpy(space->window, vm->window, SUPERVISOR_SLOTS * sizeof(*vm->window));

    const struct k32_elf_space previous = {
        .window = vm->window, .physical = vm->window_pa, .elf_pages = vm->elf_pages,
    };
    link_window(vm, space->physical);
    vm->window_pa = space->physical;
    vm->window = space->window;
    vm->elf_pages = space->elf_pages;
    *space = previous;
    return K_OK;
}

int k32_vm_elf_space_destroy(const struct k32_vm *vm, struct k32_elf_space *space)
{
    if (!vm || !vm->pmm || !vm->resolve || !space || !user_window_ready(vm) ||
        !data_page(vm, space->physical) || !elf_space_valid(vm, space))
        return K_EINVAL;
    if (space->elf_pages) return K_EBUSY;
    for (size_t i = SUPERVISOR_SLOTS; i < K32_VM_ENTRIES; ++i)
        if (k32_page_read(&space->window[i])) return K32_VM_CORRUPT;
    int error = k_pages_free(vm->pmm, space->physical, WINDOW_TABLES);
    if (!error) *space = (struct k32_elf_space){0};
    return error;
}

static bool elf_va(const struct k32_vm *vm, uint64_t va)
{
    return vm && !vm->user_first && va >= K32_ELF_BASE && va < K32_USER_TOP &&
           va != K32_ELF_GUARD && aligned(va) && user_window_ready(vm);
}

static bool elf_page_flags(uint32_t flags)
{
    return flags == K_VM_USER || flags == (K_VM_USER | K_VM_EXEC) ||
           flags == (K_VM_USER | K_VM_WRITE);
}

static k32_page_entry *identity_slot(const struct k32_vm *vm, uint32_t pa)
{
    k32_page_bits pde = k32_page_read(&vm->directory[pa >> K32_PDE_SHIFT]);
    uint32_t table = pde & FRAME_MASK;
    if ((pde & ~(k32_page_bits)(FRAME_MASK | ACCESSED)) != (PRESENT | WRITABLE) ||
        table < vm->tables || table - vm->tables >= vm->table_pages * K_PAGE_SIZE)
        return NULL;
    k32_page_entry *ptes = vm->resolve(table, K_PAGE_SIZE);
    return ptes ? &ptes[(pa / K_PAGE_SIZE) % K32_PTE_ENTRIES] : NULL;
}

/* Resolve a page through its supervisor identity mapping. */
static unsigned char *elf_identity_alias(const struct k32_vm *vm, uint32_t pa, bool writable)
{
    const k32_page_entry *pte = identity_slot(vm, pa);
    k32_page_bits expected = leaf_bits(pa, writable ? K_VM_WRITE : 0);
    if (!pte || (k32_page_read(pte) & ~(k32_page_bits)(ACCESSED | DIRTY)) != expected)
        return NULL;
    return vm->resolve(pa, K_PAGE_SIZE);
}

#ifdef K32_RELEASE_MEDIA
_Static_assert(K32_VM_BASE + K32_WINDOW_ENTRIES * K_PAGE_SIZE == K32_USER_TOP,
               "the bulk allocation follows the Native32 stack window");

int k32_vm_bulk_alloc(const struct k32_vm *vm, struct k32_bulk_memory *bulk, uint32_t pages)
{
    if (!pages || pages > K32_BULK_PAGES || bulk->pages) return K_EINVAL;
    if (!user_window_ready(vm)) return K32_VM_CORRUPT;
    k32_page_entry *entries = user_slot(vm, K32_USER_TOP);
    for (uint32_t i = 0; i < pages; ++i)
        if (k32_page_read(&entries[i])) return K32_VM_CORRUPT;
    uint64_t physical;
    int error = k_pages_alloc(vm->pmm, pages, &physical);
    if (error) return error;
    size_t bytes = pages * K_PAGE_SIZE;
    void *memory = vm->resolve(physical, bytes);
    if (!memory)
        return k_pages_free(vm->pmm, physical, pages) ? K32_VM_CORRUPT : K_EFAULT;
    memset(memory, 0, bytes);
    for (uint32_t i = 0; i < pages; ++i) {
        uint32_t offset = i * K_PAGE_SIZE;
        k32_page_write(&entries[i], leaf_bits((uint32_t)physical + offset, K_VM_USER | K_VM_WRITE));
        vm->invalidate(K32_USER_TOP + offset);
    }
    *bulk = (struct k32_bulk_memory){(uint32_t)physical, pages};
    return K_OK;
}

int k32_vm_bulk_alias(const struct k32_vm *vm, const struct k32_bulk_memory *bulk,
                     uint32_t address, unsigned char **alias)
{
    if (address < K32_USER_TOP || !aligned(address) ||
        (address - K32_USER_TOP) / K_PAGE_SIZE >= bulk->pages)
        return K_EFAULT;
    uint32_t pa = bulk->physical + address - K32_USER_TOP;
    if (!user_window_ready(vm) || bulk->pages > K32_BULK_PAGES ||
        !data_page(vm, bulk->physical) || !data_page(vm, pa) ||
        vm->pmm->runs[(bulk->physical - vm->pmm->base) / K_PAGE_SIZE] != bulk->pages ||
        (k32_page_read(user_slot(vm, address)) & ~(k32_page_bits)(ACCESSED | DIRTY)) !=
            leaf_bits(pa, K_VM_USER | K_VM_WRITE))
        return K32_VM_CORRUPT;
    *alias = elf_identity_alias(vm, pa, true);
    return *alias ? K_OK : K32_VM_CORRUPT;
}

int k32_vm_bulk_free(const struct k32_vm *vm, struct k32_bulk_memory *bulk)
{
    if (!bulk->pages) return K_OK;
    for (uint32_t i = 0; i < bulk->pages; ++i) {
        unsigned char *alias;
        if (k32_vm_bulk_alias(vm, bulk, K32_USER_TOP + i * K_PAGE_SIZE, &alias))
            return K32_VM_CORRUPT;
    }
    for (uint32_t i = 0; i < bulk->pages; ++i) {
        uint32_t address = K32_USER_TOP + i * K_PAGE_SIZE;
        k32_page_write(user_slot(vm, address), 0);
        vm->invalidate(address);
    }
    if (k_pages_free(vm->pmm, bulk->physical, bulk->pages)) return K32_VM_CORRUPT;
    *bulk = (struct k32_bulk_memory){0};
    return K_OK;
}
#endif

#ifdef K32_PAE
int k32_vm_code_alias_write(const struct k32_vm *vm, uint64_t physical, bool writable)
{
    if (!data_page(vm, physical) || physical > UINT32_MAX) return K_EFAULT;
    k32_page_entry *pte = identity_slot(vm, (uint32_t)physical);
    k32_page_bits old = leaf_bits((uint32_t)physical, writable ? 0 : K_VM_WRITE);
    if (!pte || (k32_page_read(pte) & ~(k32_page_bits)(ACCESSED | DIRTY)) != old)
        return K_EFAULT;
    k32_page_write(pte, leaf_bits((uint32_t)physical, writable ? K_VM_WRITE : 0));
    vm->invalidate((uint32_t)physical);
    return K_OK;
}
#endif

int k32_vm_elf_alias(const struct k32_vm *vm, const struct k_image *image, uint32_t va,
                     bool writable, unsigned char **alias)
{
    if (va < K32_ELF_BASE || va >= K32_USER_TOP || !aligned(va))
        return K_EFAULT;
    if (!vm || !vm->pmm || !vm->resolve || vm->user_first || !user_window_ready(vm) ||
        !image->page_count || image->page_count > K_IMAGE_MAX_PAGES ||
        vm->elf_pages != image->page_count)
        return K32_VM_CORRUPT;

    k32_page_bits pte = k32_page_read(user_slot(vm, va));
    if (va == K32_ELF_GUARD) return pte ? K32_VM_CORRUPT : K_EFAULT;
    const struct k_image_page *owner = NULL;
    for (size_t i = 0; i < image->page_count; ++i) {
        if (image->pages[i].virtual_address != va) continue;
        if (owner) return K32_VM_CORRUPT;
        owner = &image->pages[i];
    }
    if (!owner)
        return (pte & (PRESENT | USER)) == (PRESENT | USER) ? K32_VM_CORRUPT : K_EFAULT;

    uint64_t pa = owner->physical_address;
    bool can_write = owner->flags & K_VM_WRITE;
    bool sealed = owner->flags & K_IMAGE_SEALED_CODE;
    k32_page_bits expected = leaf_bits((uint32_t)pa, owner->flags);
    if (!elf_page_flags(owner->flags & ~K_IMAGE_SEALED_CODE) ||
        (sealed && (!K32_PTE_NX || can_write)) || pa > UINT32_MAX || !data_page(vm, pa) ||
        (pte & ~(k32_page_bits)(ACCESSED | DIRTY)) != expected ||
        vm->pmm->runs[(pa - vm->pmm->base) / K_PAGE_SIZE] != 1)
        return K32_VM_CORRUPT;
    if (writable && !can_write) return K_EFAULT;
    *alias = elf_identity_alias(vm, (uint32_t)pa, !sealed);
    return *alias ? K_OK : K32_VM_CORRUPT;
}

int k32_vm_elf_map(struct k32_vm *vm, uint64_t va, uint64_t pa, uint32_t flags)
{
    if (!elf_va(vm, va) || !elf_page_flags(flags)) return K_EINVAL;
    int error = map_owned(vm, va, pa, flags);
    if (!error) ++vm->elf_pages;
    return error;
}

static bool window_alias(const struct k32_vm *vm, uint32_t address, uint32_t physical)
{
    size_t own = (address - K32_VM_BASE) / K_PAGE_SIZE;
    for (size_t i = 0; i < K32_VM_ENTRIES; ++i) {
        k32_page_bits bits = k32_page_read(&vm->window[i]);
        if (i != own && (bits & (PRESENT | FRAME_MASK)) == (PRESENT | physical))
            return true;
    }
    return false;
}

int k32_vm_change_access(const struct k32_vm *vm, struct k_image *image, uint32_t address,
                         size_t pages, uint32_t flags, bool publish)
{
    if (!elf_va(vm, address) || !image || !pages || pages > (K32_USER_TOP - address) / K_PAGE_SIZE)
        return K_EINVAL;
    if ((flags && flags != K_VM_WRITE && flags != K_VM_EXEC) || (publish && flags != K_VM_EXEC))
        return K_EINVAL;
    if (flags == K_VM_EXEC && !K32_PTE_NX) return K_ENOSYS;
    if (image->page_count > K_IMAGE_MAX_PAGES || vm->elf_pages != image->page_count)
        return K32_VM_CORRUPT;
    const uint32_t end = address + pages * K_PAGE_SIZE;
    size_t found = 0;
    for (size_t i = 0; i < image->page_count; ++i) {
        const struct k_image_page *page = &image->pages[i];
        if (page->virtual_address < address || page->virtual_address >= end) continue;
        unsigned char *alias;
        if (k32_vm_elf_alias(vm, image, (uint32_t)page->virtual_address, false, &alias))
            return K32_VM_CORRUPT;
        bool sealed = page->flags & K_IMAGE_SEALED_CODE;
        if (publish) {
            if (page->flags != (K_VM_USER | K_VM_WRITE) ||
                window_alias(vm, (uint32_t)page->virtual_address, (uint32_t)page->physical_address))
                return K32_VM_POLICY;
        } else if ((flags == K_VM_WRITE && sealed) ||
                   (!sealed && (flags == K_VM_EXEC || (page->flags & K_VM_EXEC)))) {
            return K32_VM_POLICY;
        }
        ++found;
    }
    if (found != pages) return K32_VM_CORRUPT;
    /* The active syscall owns the page table with interrupts disabled. The
     * preflight above keeps the whole operation free of partial changes. */
    for (size_t i = 0; i < image->page_count; ++i) {
        struct k_image_page *page = &image->pages[i];
        uint64_t va = page->virtual_address;
        if (va < address || va >= end) continue;
        uint32_t pa = (uint32_t)page->physical_address;
        uint32_t access = K_VM_USER | flags | (page->flags & K_IMAGE_SEALED_CODE);
        if (publish) {
            k32_page_entry *identity = identity_slot(vm, pa);
            k32_page_write(identity, leaf_bits(pa, 0));
            vm->invalidate(pa);
            access |= K_IMAGE_SEALED_CODE;
        }
        if (page->flags == access) continue;
        k32_page_entry *pte = user_slot(vm, (uint32_t)va);
        k32_page_write(pte, leaf_bits(pa, access));
        page->flags = access;
        vm->invalidate((uint32_t)va);
    }
    return K_OK;
}

int k32_vm_elf_unmap(struct k32_vm *vm, uint64_t va, uint64_t *pa)
{
    if (!elf_va(vm, va) || !vm->elf_pages) return K_EINVAL;
    int error = unmap_owned(vm, va, pa, USER);
    if (!error) --vm->elf_pages;
    return error;
}
#endif

int k32_vm_user_start(struct k32_vm *vm, struct k32_user_pages *pages,
                      const void *image, size_t size, uint32_t target)
{
    if (!vm || !vm->pmm || !pages || !image || !size || size > K_PAGE_SIZE)
        return K_EINVAL;
    if (vm->user_first || pages->first) return K_EBUSY;
#ifdef K32_ELF32
    if (vm->elf_pages) return K_EBUSY;
#endif
    if (!user_window_ready(vm) || k32_page_read(user_slot(vm, K32_USER_GUARD))) return K_EFAULT;
    for (unsigned i = 0; i < 3; ++i)
        if (k32_page_read(user_slot(vm, user_va[i]))) return K_EBUSY;

    uint64_t first;
    int error = k_pages_alloc(vm->pmm, 3, &first);
    if (error) return error;
    unsigned char *memory = vm->resolve(first, 3 * K_PAGE_SIZE);
    if (!memory)
        return k_pages_free(vm->pmm, first, 3) ? K_EFAULT : K_ENOMEM;
    memset(memory, 0, 3 * K_PAGE_SIZE);
    memcpy(memory, image, size);
    uint32_t *args = (void *)(memory + K_PAGE_SIZE);
    args[0] = target;
    args[1] = (uint32_t)first; /* A fixture uses this PA to test the supervisor alias. */

    for (unsigned i = 0; i < 3; ++i) {
        uint32_t pa = (uint32_t)first + i * K_PAGE_SIZE;
        k32_page_write(user_slot(vm, user_va[i]), leaf_bits(pa, K_VM_USER | (i ? K_VM_WRITE : K_VM_EXEC)));
        vm->invalidate(user_va[i]);
    }
    vm->user_first = pages->first = first;
    return K_OK;
}

int k32_vm_user_finish(struct k32_vm *vm, struct k32_user_pages *pages)
{
    if (!vm || !vm->pmm || !pages || !pages->first || pages->first != vm->user_first)
        return K_EINVAL;
    if (!user_window_ready(vm) || k32_page_read(user_slot(vm, K32_USER_GUARD))) return K_EFAULT;
    /* Validate the allocator's run before removing any mapping. There are
     * no other allocator callers in this foreground operation. */
    const struct k_pmm *pmm = vm->pmm;
    if (!aligned(pages->first) || pages->first < pmm->base || pages->first >= pool_end(pmm))
        return K_EFAULT;
    size_t index = (pages->first - pmm->base) / K_PAGE_SIZE;
    if (pmm->pages - index < 3 || pmm->runs[index] != 3 ||
        pmm->runs[index + 1] != UINT32_MAX || pmm->runs[index + 2] != UINT32_MAX)
        return K_EFAULT;
    for (unsigned i = 0; i < 3; ++i) {
        k32_page_bits expected = leaf_bits((uint32_t)pages->first + i * K_PAGE_SIZE,
                                       K_VM_USER | (i ? K_VM_WRITE : K_VM_EXEC));
        if ((k32_page_read(user_slot(vm, user_va[i])) & ~(k32_page_bits)(ACCESSED | DIRTY)) != expected)
            return K_EFAULT;
    }
    for (unsigned i = 0; i < 3; ++i) {
        k32_page_write(user_slot(vm, user_va[i]), 0);
        vm->invalidate(user_va[i]);
    }
    int error = k_pages_free(vm->pmm, pages->first, 3);
    if (!error) vm->user_first = pages->first = 0;
    return error;
}
#endif
