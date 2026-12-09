/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_BIOS_INFO_H
#define K32_BIOS_INFO_H
#include <bsd/kernel.h>
/* Little endian wire buffer at 0x5000, loader-owned, immutable through boot.
 * Only byte arrays: no padding, pointers or unaligned scalar access. */
struct k32_wire_header { unsigned char magic[4],version[4],size[4],count[4],stride[4],source[4],status[4],calls[4]; };
_Static_assert(sizeof(struct k32_wire_header)==32,"BIOS header size");
_Static_assert(offsetof(struct k32_wire_header,status)==24,"ASM status offset");
_Static_assert(offsetof(struct k32_wire_header,count)==12,"ASM count offset");
#define K32_BIOS_BYTES 1568u
int k32_bios_decode(const void *,size_t,struct k_boot_info *);
int k32_bios_layout(const struct k_boot_info *,uint64_t,uint64_t);
#endif
