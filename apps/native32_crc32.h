/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef ELFDOS_NATIVE32_CRC32_H
#define ELFDOS_NATIVE32_CRC32_H

#include <stdint.h>

static inline uint32_t crc32(uint32_t crc, const unsigned char *data, uint32_t length)
{
    while (length--) {
        crc ^= *data++;
        for (unsigned i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return crc;
}

#endif
