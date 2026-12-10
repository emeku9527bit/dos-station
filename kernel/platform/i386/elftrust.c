/* SPDX-License-Identifier: BSD-2-Clause */
#include "elftrust.h"
#include <bsd/storage.h>
#include <string.h>

#include "elftrust-default.h"

enum {
    TRUST_INLINE = 16,
    TRUST_LIMIT = 2 * K_FAT_ROOT_MAX,
    TRUST_PAGES = (TRUST_LIMIT * sizeof(struct k32_trust_entry) + K_PAGE_SIZE - 1) / K_PAGE_SIZE,
};

static struct k32_trust_entry inline_approved[TRUST_INLINE];
static struct k32_trust_entry *approved = inline_approved;
static size_t approved_count;

bool k32_elftrust_path(const char *path, char canonical[BSD_DOS_PATH_CAPACITY])
{
    size_t length = bsd_dos_path(path, canonical);
    return (length >= 8 && !strcmp(canonical + length - 4, ".ELF")) ||
           (length >= 7 && !strcmp(canonical + length - 3, ".SO"));
}

static struct k32_trust_entry *find_approved(const char *path)
{
    for (size_t i = 0; i < approved_count; ++i)
        if (!strcmp(path, approved[i].path)) return &approved[i];
    return NULL;
}

static const struct k32_trust_entry *find(const char *path)
{
    const struct k32_trust_entry *entry = find_approved(path);
    if (entry) return entry;
    for (size_t i = 0; i < sizeof(shipped) / sizeof(shipped[0]); ++i)
        if (!strcmp(path, shipped[i].path)) return &shipped[i];
    return NULL;
}

int k32_elftrust_check(char drive, const char *name, const void *bytes, size_t length)
{
    char path[BSD_DOS_PATH_CAPACITY] = {drive, ':', '\\'};
    if (!name || strlen(name) > sizeof(path) - 4) return K_EINVAL;
    strcpy(path + 3, name);
    char canonical[BSD_DOS_PATH_CAPACITY];
    if (!k32_elftrust_path(path, canonical)) return K_EINVAL;
    const struct k32_trust_entry *entry = find(canonical);
    if (!entry) return K_EACCES;
    uint8_t digest[K_SHA256_BYTES];
    k_sha256(bytes, length, digest);
    return memcmp(entry->digest, digest, sizeof(digest)) ? K_EACCES : K_OK;
}

void k32_elftrust_hex(const uint8_t digest[K_SHA256_BYTES], char hex[K32_TRUST_HEX])
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < K_SHA256_BYTES; ++i) {
        hex[2 * i] = digits[digest[i] >> 4];
        hex[2 * i + 1] = digits[digest[i] & 15];
    }
    hex[K32_TRUST_HEX - 1] = 0;
}

uint32_t k32_elftrust_pages(void)
{
    return approved == inline_approved ? 0 : TRUST_PAGES;
}

int k32_elftrust_approve(struct k_pmm *pmm, const struct k_hal *hal,
                         const struct k32_trust_entry *batch, size_t count)
{
    if (!count) return K_ENOENT;

    size_t total = approved_count;
    for (size_t i = 0; i < count; ++i)
        if (!find_approved(batch[i].path)) ++total;
    if (total > TRUST_LIMIT) return K_ERANGE;

    if (total > TRUST_INLINE && !k32_elftrust_pages()) {
        uint64_t allocation;
        int error = k_pages_alloc(pmm, TRUST_PAGES, &allocation);
        if (error) return error;
        approved = hal->phys_to_virt(allocation);
        if (!approved) __builtin_trap();
        memcpy(approved, inline_approved, approved_count * sizeof(*approved));
    }
    /* All fallible work is complete. Publish the selected path/digest pairs. */
    for (size_t i = 0; i < count; ++i) {
        struct k32_trust_entry *entry = find_approved(batch[i].path);
        if (!entry) entry = &approved[approved_count++];
        *entry = batch[i];
    }
    return K_OK;
}

int k32_elftrust_add(struct k_pmm *pmm, const struct k_hal *hal, const char *path,
                     const uint8_t digest[K_SHA256_BYTES], const char *expected)
{
    struct k32_trust_entry entry = {0};
    char hex[K32_TRUST_HEX];
    if (!k32_elftrust_path(path, entry.path) || strlen(expected) != sizeof(hex) - 1) return K_EINVAL;
    k32_elftrust_hex(digest, hex);
    for (size_t i = 0; i < sizeof(hex) - 1; ++i)
        if (bsd_dos_upper(hex[i]) != bsd_dos_upper(expected[i])) return K_EACCES;
    memcpy(entry.digest, digest, sizeof(entry.digest));
    return k32_elftrust_approve(pmm, hal, &entry, 1);
}

static void print_entry(const struct k_hal *console, const struct k32_trust_entry *entry)
{
    char hex[K32_TRUST_HEX];
    k32_elftrust_hex(entry->digest, hex);
    k_log(console, hex);
    k_log(console, "  ");
    k_log(console, entry->path);
    k_log(console, "\n");
}

void k32_elftrust_list(const struct k_hal *console)
{
    k_log(console, ELF_TRUST_MODE "\n");
    for (size_t i = 0; i < sizeof(shipped) / sizeof(shipped[0]); ++i)
        if (!find_approved(shipped[i].path)) print_entry(console, &shipped[i]);
    for (size_t i = 0; i < approved_count; ++i) print_entry(console, &approved[i]);
}
