/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_K32_CONSOLE_H
#define BSD_K32_CONSOLE_H

#include <bsd/kernel.h>

/* Bytes and readiness use the shell_serial.h input status values. */
bool k32_console_init(void);
void k32_console_attach(const struct k_framebuffer *);
void k32_console_show_text(void);
void k32_console_show_graphics(void);
int k32_console_read(void);
int k32_console_peek(void);
int k32_console_input_state(void);
bool k32_console_reset_input(void);
void k32_console_write(const char *, size_t);

#endif
