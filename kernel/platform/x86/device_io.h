/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_X86_DEVICE_IO_H
#define BSD_X86_DEVICE_IO_H

#include <stddef.h>
#include <stdint.h>

uint32_t bsd_in32(uint16_t port);
void bsd_out32(uint16_t port, uint32_t value);
void x86_dma_fence(void);
int x86_device_mmio_map(uint64_t address, size_t length, volatile void **out);

#endif
