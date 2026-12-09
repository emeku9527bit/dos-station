/* SPDX-License-Identifier: BSD-2-Clause */
#include "dos_mz.h"
#include <string.h>

enum { MZ_HEADER = 28, NEW_HEADER_OFFSET = 0x3c, NEW_HEADER_SIZE = 0x40 };

static uint16_t word(const unsigned char *p)
{
    return (uint16_t)p[0] | (uint16_t)p[1] << 8;
}

static bool has_new_header(const unsigned char *file, size_t length)
{
    if (length < NEW_HEADER_SIZE) return false;
    const unsigned char *field = file + NEW_HEADER_OFFSET;
    uint32_t offset = word(field) | (uint32_t)word(field + 2) << 16;
    if (offset < NEW_HEADER_SIZE || offset > length - 2) return false;
    const unsigned char *signature = file + offset;
    return (!memcmp(signature, "PE", 2) && length - offset >= 4 && !signature[2] && !signature[3]) ||
           !memcmp(signature, "NE", 2) || !memcmp(signature, "LE", 2) || !memcmp(signature, "LX", 2);
}

static uint32_t relocation_target(const unsigned char *entry)
{
    return 16u * word(entry + 2) + word(entry);
}

int k32_mz_inspect(const unsigned char *file, size_t length, struct k32_mz_image *image)
{
    if (!file || !image || length < MZ_HEADER || memcmp(file, "MZ", 2)) return K_EINVAL;
    if (has_new_header(file, length) || word(file + 26)) return K_ENOSYS;
    uint16_t last = word(file + 2), pages = word(file + 4);
    if (!pages || last >= 512) return K_EINVAL;
    uint32_t declared = ((uint32_t)pages - 1) * 512 + (last ? last : 512);
    if (declared < length) return K_ENOSYS;
    uint32_t header = 16u * word(file + 8);
    uint16_t relocations = word(file + 6), reloc_offset = word(file + 24);
    if (declared != length || header < MZ_HEADER || header >= declared ||
        (relocations && (reloc_offset < MZ_HEADER || reloc_offset > header ||
                         relocations * 4u > header - reloc_offset)))
        return K_EINVAL;

    uint32_t module = declared - header;
    uint32_t paragraphs = (module + 15) / 16;
    uint16_t minimum = word(file + 10), maximum = word(file + 12);
    const uint32_t limit = (K32_MZ_MEMORY_MAX - K32_MZ_PSP_BYTES) / 16;
    if (minimum > maximum || paragraphs + minimum > limit) return K_ENOSYS;
    uint32_t allocated = paragraphs + maximum;
    if (allocated > limit) allocated = limit;

    uint16_t ss = word(file + 14), sp = word(file + 16);
    uint16_t ip = word(file + 20), cs = word(file + 22);
    uint32_t stack_top = 16u * ss + (sp ? sp : 0x10000u);
    if (16u * cs + ip >= module || (sp && sp < 32) || stack_top > 16u * allocated)
        return K_EINVAL;
    for (unsigned i = 0; i < relocations; ++i) {
        uint32_t target = relocation_target(file + reloc_offset + 4 * i);
        if (target >= module || module - target < 2) return K_EINVAL;
    }
    *image = (struct k32_mz_image){
        .offset = header, .length = module, .memory_bytes = K32_MZ_PSP_BYTES + 16 * allocated,
        .relocation_offset = reloc_offset, .relocations = relocations,
        .cs = cs, .ip = ip, .ss = ss, .sp = sp,
    };
    return K_OK;
}

void k32_mz_load(const unsigned char *file, const struct k32_mz_image *image,
                 unsigned char *module, uint16_t segment)
{
    memcpy(module, file + image->offset, image->length);
    for (unsigned i = 0; i < image->relocations; ++i) {
        unsigned char *target = module + relocation_target(file + image->relocation_offset + 4 * i);
        uint16_t relocated = word(target) + segment;
        target[0] = (uint8_t)relocated;
        target[1] = relocated >> 8;
    }
}
