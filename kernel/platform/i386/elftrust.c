/* SPDX-License-Identifier: BSD-2-Clause */
#include "elftrust.h"
#include <string.h>

struct trust_entry {
    char path[BSD_DOS_PATH_CAPACITY];
    uint8_t digest[K_SHA256_BYTES];
};

#include "elftrust-default.h"

static struct trust_entry approved[16];
static size_t approved_count;

bool k32_elftrust_path(const char *path, char canonical[BSD_DOS_PATH_CAPACITY])
{
    size_t length = bsd_dos_path(path, canonical);
    return (length >= 8 && !strcmp(canonical + length - 4, ".ELF")) ||
           (length >= 7 && !strcmp(canonical + length - 3, ".SO"));
}

static struct trust_entry *find_approved(const char *path)
{
    for (size_t i = 0; i < approved_count; ++i)
        if (!strcmp(path, approved[i].path)) return &approved[i];
    return NULL;
}

static const struct trust_entry *find(const char *path)
{
    const struct trust_entry *entry = find_approved(path);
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
    const struct trust_entry *entry = find(canonical);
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

int k32_elftrust_add(const char *path, const uint8_t digest[K_SHA256_BYTES], const char *expected)
{
    char canonical[BSD_DOS_PATH_CAPACITY], hex[K32_TRUST_HEX];
    if (!k32_elftrust_path(path, canonical) || strlen(expected) != sizeof(hex) - 1) return K_EINVAL;
    k32_elftrust_hex(digest, hex);
    for (size_t i = 0; i < sizeof(hex) - 1; ++i)
        if (bsd_dos_upper(hex[i]) != bsd_dos_upper(expected[i])) return K_EACCES;
    struct trust_entry *entry = find_approved(canonical);
    if (!entry) {
        if (approved_count == sizeof(approved) / sizeof(approved[0])) return K_ERANGE;
        entry = &approved[approved_count++];
        strcpy(entry->path, canonical);
    }
    memcpy(entry->digest, digest, K_SHA256_BYTES);
    return K_OK;
}

static void print_entry(const struct k_hal *console, const struct trust_entry *entry)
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
