/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_PIT_H
#define K32_PIT_H
#include <stdbool.h>
#include <stdint.h>

#define K32_IRQ0_VECTOR 0x20u
#define K32_IRQ4_VECTOR 0x24u
#define K32_PIT_INPUT_HZ 1193182u
/* Channel 0, binary mode 2. Zero signals unsupported requests. */
static inline uint16_t k32_pit_reload(uint32_t hz)
{
    return hz >= 19 && hz <= 1000 ? (uint16_t)(K32_PIT_INPUT_HZ / hz) : 0;
}

int k32_pit_start(uint32_t hz);
uint64_t k32_pit_ticks(void);
void k32_pit_idle(void);
#if K32_XHCI_TEST == 14
uintptr_t k32_irq_save(void);
void k32_irq_restore(uintptr_t flags);
#endif
void k32_pit_stop(void);
bool k32_pit_armed(void);
/* Foreground, with IF clear. */
bool k32_pic_irq0_in_service(void);
#ifdef K32_SHELL
void k32_pic_enable_irq4(void);
#endif
/* True only for an IRQ consumed by the PIC path. */
int k32_pic_dispatch(uint32_t vector);
#endif
