/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_AC97_H
#define K32_AC97_H
#include <bsd/kernel.h>

void k32_ac97_init(struct k_pmm *, const struct k_hal *);
int k32_ac97_open(void);
int k32_ac97_write(const void *, size_t bytes);
int k32_ac97_drain(void);
void k32_ac97_close(void);
#endif
