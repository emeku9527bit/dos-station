/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_X86_TEXT_CONSOLE_H
#define BSD_X86_TEXT_CONSOLE_H

#include <bsd/kernel.h>

enum { X86_TEXT_COLUMNS = 80, X86_TEXT_ROWS = 30 };

struct x86_text_console {
  volatile uint32_t *pixels;
  size_t stride, columns, rows, column, row;
  uint32_t foreground;
  bool visible;
  uint8_t cells[X86_TEXT_ROWS][X86_TEXT_COLUMNS];
};

bool x86_text_console_init(struct x86_text_console *console, const struct k_framebuffer *fb);
void x86_text_console_show(struct x86_text_console *console);
void x86_text_console_write(struct x86_text_console *console, const char *text, size_t length);

#endif
