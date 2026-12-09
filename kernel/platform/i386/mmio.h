/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_MMIO_H
#define K32_MMIO_H
#include <bsd/kernel.h>

int k32_mmio_map(uint64_t address, size_t length, volatile void **out);
#ifdef K32_MMIO_TEST
int k32_mmio_probe(const struct k_pmm *, const struct k_hal *);
#endif
#endif
