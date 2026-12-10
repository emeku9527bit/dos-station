/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_VM32_H
#define K32_VM32_H
#include "pmm_boot.h"
#include "paging32.h"

#ifdef K32_USER
#include "user32.h"
#endif

#define K32_VM_BASE UINT64_C(0xe0000000)
#define K32_WINDOW_ENTRIES 1024u
#ifdef K32_RELEASE_MEDIA
#define K32_BULK_PAGES 2048u
#else
#define K32_BULK_PAGES 0u
#endif
#define K32_VM_ENTRIES (K32_WINDOW_ENTRIES + K32_BULK_PAGES)
#define K32_VM_SIZE ((uint64_t)K32_VM_ENTRIES * K_PAGE_SIZE)

struct k32_vm {
    struct k_pmm *pmm;
    k32_page_entry *directory, *window;
    uint64_t root, tables;
    uint32_t table_pages;
    void (*invalidate)(uint32_t va);
#ifdef K32_USER
    void *(*resolve)(uint64_t pa, size_t size);
    uint64_t user_first;
#endif
#ifdef K32_ELF32
    size_t elf_pages;
    uint32_t window_pa;
#endif
};

int k32_vm_prepare(struct k32_vm *vm, struct k_pmm *pmm, uint64_t metadata,
                   const struct k32_span *low, size_t count,
                   void *(*resolve)(uint64_t pa, size_t size),
                   void (*invalidate)(uint32_t va));
int k32_vm_map(struct k32_vm *vm, uint64_t va, uint64_t pa, uint32_t flags);
int k32_vm_unmap(struct k32_vm *vm, uint64_t va, uint64_t *pa);
#ifdef K32_USER
int k32_vm_user_start(struct k32_vm *vm, struct k32_user_pages *pages,
                      const void *image, size_t size, uint32_t target);
int k32_vm_user_finish(struct k32_vm *vm, struct k32_user_pages *pages);
int k32_hal_user_start(struct k32_user_pages *pages, const void *image, size_t size, uint32_t target);
int k32_hal_user_finish(struct k32_user_pages *pages);
#endif
#ifdef K32_ELF32
/* The syscall adapter terminates a corrupt VM and reports policy refusals. */
enum { K32_VM_CORRUPT = 1, K32_VM_POLICY = 2 };
/* The slot owns the inactive table. A swap exchanges it with the loaded window. */
struct k32_elf_space {
    k32_page_entry *window;
    uint32_t physical;
    size_t elf_pages;
};

int k32_vm_elf_space_create(const struct k32_vm *vm, struct k32_elf_space *space);
int k32_vm_elf_space_swap(struct k32_vm *vm, struct k32_elf_space *space);
int k32_vm_elf_space_destroy(const struct k32_vm *vm, struct k32_elf_space *space);
int k32_hal_elf_space_swap(struct k32_elf_space *space);
int k32_vm_elf_alias(const struct k32_vm *vm, const struct k_image *image, uint32_t va,
                     bool writable, unsigned char **alias);
int k32_vm_elf_map(struct k32_vm *vm, uint64_t va, uint64_t pa, uint32_t flags);
int k32_vm_elf_unmap(struct k32_vm *vm, uint64_t va, uint64_t *pa);
int k32_vm_change_access(const struct k32_vm *, struct k_image *, uint32_t address,
                         size_t pages, uint32_t flags, bool publish);
#ifdef K32_PAE
int k32_vm_code_alias_write(const struct k32_vm *, uint64_t physical, bool writable);
int k32_hal_code_alias_write(uint64_t physical, bool writable);
void k32_hal_sync_code(void);
#endif
int k32_hal_elf_map(uint64_t va, uint64_t pa, uint32_t flags);
int k32_hal_elf_unmap(uint64_t va, uint64_t *pa);
#ifdef K32_RELEASE_MEDIA
struct k32_bulk_memory {
    uint32_t physical, pages;
};
int k32_vm_bulk_alloc(const struct k32_vm *, struct k32_bulk_memory *, uint32_t pages);
int k32_vm_bulk_free(const struct k32_vm *, struct k32_bulk_memory *);
int k32_vm_bulk_alias(const struct k32_vm *, const struct k32_bulk_memory *,
                     uint32_t address, unsigned char **alias);
#endif
#endif
int k32_paging_acceptance(struct k_pmm *pmm, uint64_t metadata, const struct k_hal *hal);
int k32_hal_map(uint64_t va, uint64_t pa, uint32_t flags);
int k32_hal_unmap(uint64_t va, uint64_t *pa);
void *k32_hal_phys(uint64_t pa);
#endif
