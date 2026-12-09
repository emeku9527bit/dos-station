/* SPDX-License-Identifier: BSD-2-Clause */
#include "vbe.h"
#include <bsd/storage.h>

static uint16_t le16(const unsigned char *p)
{
    return (uint16_t)p[0] | (uint16_t)p[1] << 8;
}

static uint32_t le32(const unsigned char *p)
{
    return le16(p) | (uint32_t)le16(p + 2) << 16;
}

int k32_vbe_decode(const void *data, size_t size, uint32_t *physical, struct k_framebuffer *mode)
{
    if (!data || !physical || !mode || size != K32_VBE_BYTES) return K_EINVAL;
    const unsigned char *header = data;
    if (!le32(header)) return K_ENODEV;
    uint16_t version = le16(header + 8);
    uint16_t number = le16(header + 12);
    if (le32(header) != 0x5632334b || le16(header + 4) != 1 || le16(header + 6) != size ||
        version < 0x0200 || number < 0x100 || number > 0x1ff || le16(header + 14))
        return K_EINVAL;

    const unsigned char *info = header + 16;
    if ((le16(info) & 0x99) != 0x99 || le16(info + 18) != 640 || le16(info + 20) != 480 ||
        info[24] != 1 || info[25] != 32 || info[27] != 6)
        return K_EINVAL;
    uint16_t pitch = le16(info + (version >= 0x0300 ? 50 : 16));
    const unsigned char *color = info + (version >= 0x0300 ? 54 : 31);
    if (pitch > 4096 || color[0] != 8 || color[2] != 8 || color[4] != 8) return K_EINVAL;

    uint32_t address = le32(info + 40);
    uint32_t extent = (uint32_t)pitch * 480;
    if (address < 0x100000 || address % 4 || extent > ((uint32_t)le16(header + 10) << 16) ||
        (uint64_t)address + extent > (UINT64_C(1) << 32))
        return K_EINVAL;
    const struct k_framebuffer decoded = {
        .width = 640, .height = 480, .pitch = pitch, .bytes = extent, .bpp = 32,
        .red_shift = color[1], .green_shift = color[3], .blue_shift = color[5],
    };
    if (!k_framebuffer_layout_valid(&decoded)) return K_EINVAL;
    *mode = decoded;
    *physical = address;
    return K_OK;
}

#ifdef K32_VBE
#include "mmio.h"

static struct k_framebuffer display;

void k32_vbe_init(const struct k_hal *hal)
{
    struct k_framebuffer mode;
    uint32_t physical;
    int error = k32_vbe_decode((const void *)K32_VBE_ADDRESS, K32_VBE_BYTES, &physical, &mode);
    if (!error) {
        volatile void *alias;
        error = k32_mmio_map(physical, (size_t)mode.bytes, &alias);
        if (!error) {
            mode.pixels = (void *)alias;
            error = k_framebuffer_mark(&mode);
            if (!error) display = mode;
        }
    }
    if (error) {
        k_log(hal, "K32 VBE unavailable status=");
        k_log_hex(hal, (uint32_t)error);
        k_log(hal, "\n");
        return;
    }
    k_log(hal, "K32 VBE 640x480x32 ready\n");
}

const struct k_framebuffer *k32_vbe_framebuffer(void)
{
    return display.pixels ? &display : NULL;
}
#endif
