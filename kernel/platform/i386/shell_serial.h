/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_SHELL_SERIAL_H
#define K32_SHELL_SERIAL_H
#include <stdbool.h>
#include <stddef.h>

enum { K32_SERIAL_EMPTY = -1, K32_SERIAL_LOSS = -2, K32_SERIAL_DISABLED = -3 };
/* Single CPU. All calls run with IF clear, including the IRQ gate and TX. */
bool k32_serial_init(void);
bool k32_serial_irq(void); /* False requests PIC masking after an unrecoverable UART condition. */
int k32_serial_read(void);
int k32_serial_read_foreground(void);
#ifdef K32_PROCESSES
int k32_serial_input_state(void); /* Zero means read can report data or loss. */
#endif
bool k32_serial_reset_input(void);
void k32_serial_write(const char *, size_t);
#endif
