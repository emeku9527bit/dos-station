/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_PORTABLE_CRC32_H
#define BSD_PORTABLE_CRC32_H

#include <stddef.h>
#include <stdint.h>

static inline uint32_t k_crc32_update(uint32_t crc, const unsigned char *data, size_t length) {
  while (length--) {
    crc ^= *data++;
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ ((0u - (crc & 1u)) & UINT32_C(0xedb88320));
  }
  return crc;
}

static inline uint32_t k_crc32(const unsigned char *data, size_t length) {
  return ~k_crc32_update(UINT32_MAX, data, length);
}

#endif
