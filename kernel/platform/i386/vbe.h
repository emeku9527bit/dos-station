/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_VBE_H
#define K32_VBE_H
#include <bsd/kernel.h>

#define K32_VBE_ADDRESS 0x5a00u
#define K32_VBE_BYTES 272u

/* The descriptor contains a 16-byte boot header and a VBE ModeInfoBlock. */
int k32_vbe_decode(const void *data, size_t size, uint32_t *physical, struct k_framebuffer *mode);
void k32_vbe_init(const struct k_hal *hal);
const struct k_framebuffer *k32_vbe_framebuffer(void);
#endif
