/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_DOS_MZ_H
#define K32_DOS_MZ_H
#include <bsd/kernel.h>

/* PSP and load module must fit below the private DOS environment window. */
enum { K32_MZ_MEMORY_MAX = 128 * 1024, K32_MZ_PSP_BYTES = 256 };

struct k32_mz_image {
    uint32_t offset, length, memory_bytes;
    uint16_t relocation_offset, relocations;
    uint16_t cs, ip, ss, sp;
};

int k32_mz_inspect(const unsigned char *file, size_t length, struct k32_mz_image *image);
void k32_mz_load(const unsigned char *file, const struct k32_mz_image *image,
                 unsigned char *module, uint16_t segment);

#endif
