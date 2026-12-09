/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_SHA256_H
#define BSD_SHA256_H
#include <stddef.h>
#include <stdint.h>

enum { K_SHA256_BYTES = 32 };
void k_sha256(const void *bytes, size_t length, uint8_t digest[K_SHA256_BYTES]);

#endif
