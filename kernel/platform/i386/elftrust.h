/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_ELFTRUST_H
#define K32_ELFTRUST_H
#include <bsd/kernel.h>
#include <bsd/sha256.h>
#include <bsd/dos_path.h>

enum { K32_TRUST_HEX = K_SHA256_BYTES * 2 + 1 };
struct k32_trust_entry {
    char path[BSD_DOS_PATH_CAPACITY];
    uint8_t digest[K_SHA256_BYTES];
};

bool k32_elftrust_path(const char *path, char canonical[BSD_DOS_PATH_CAPACITY]);
int k32_elftrust_check(char drive, const char *name, const void *bytes, size_t length);
int k32_elftrust_add(struct k_pmm *, const struct k_hal *, const char *path,
                     const uint8_t digest[K_SHA256_BYTES], const char *expected);
int k32_elftrust_approve(struct k_pmm *, const struct k_hal *, const struct k32_trust_entry *, size_t);
uint32_t k32_elftrust_pages(void);
void k32_elftrust_list(const struct k_hal *console);
void k32_elftrust_hex(const uint8_t digest[K_SHA256_BYTES], char hex[K32_TRUST_HEX]);

#endif
