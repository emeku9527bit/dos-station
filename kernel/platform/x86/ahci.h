/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_X86_AHCI_H
#define BSD_X86_AHCI_H
#include <bsd/storage.h>
#include "device_io.h"
struct ahci_stats {
    uint32_t reads, writes, flushes, dma_pages;
    bool quarantined;
};
const struct ahci_stats *ahci_stats(void);
int ahci_storage(struct k_pmm *,const struct k_hal *,bool,struct k_block **);
#endif
