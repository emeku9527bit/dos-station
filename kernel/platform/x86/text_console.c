/* SPDX-License-Identifier: BSD-2-Clause */
#include "text_console.h"
#include <string.h>
#include "oem_font.h"
#include "../../../sdk/common/ui/ascii_font.h"

enum { CELL_WIDTH = 8, CELL_HEIGHT = 16 };


bool x86_text_console_init(struct x86_text_console *console, const struct k_framebuffer *fb) {
  console->pixels = NULL;
  if (!fb || !fb->pixels || !k_framebuffer_layout_valid(fb) ||
      fb->width < CELL_WIDTH || fb->height < CELL_HEIGHT ||
      (uintptr_t)fb->pixels % sizeof(uint32_t) || fb->bytes > UINTPTR_MAX - (uintptr_t)fb->pixels)
    return false;

  console->stride = (size_t)fb->pitch / sizeof(uint32_t);
  console->columns = (size_t)fb->width / CELL_WIDTH;
  console->rows = (size_t)fb->height / CELL_HEIGHT;
  if (console->columns > X86_TEXT_COLUMNS) console->columns = X86_TEXT_COLUMNS;
  if (console->rows > X86_TEXT_ROWS) console->rows = X86_TEXT_ROWS;
  console->row = 0;
  console->column = 0;
  console->foreground = (UINT32_C(255) << fb->red_shift) |
                        (UINT32_C(255) << fb->green_shift) |
                        (UINT32_C(255) << fb->blue_shift);
  memset(console->cells, ' ', sizeof(console->cells));
  volatile uint32_t *pixels = fb->pixels;
  for (size_t y = 0; y < fb->height; ++y)
    for (size_t x = 0; x < fb->width; ++x)
      pixels[y * console->stride + x] = 0;
  console->pixels = pixels;
  console->visible = true;
  return true;
}

static void paint_cell(struct x86_text_console *console, size_t row, size_t col, uint8_t ch) {
  const bool extended = ch >= 128;
  const uint8_t *glyph = extended ? oem_glyphs[ch - 128] : ascii_glyphs[ch - ' '];
  const unsigned first_bit = extended ? 128u : 32u;
  volatile uint32_t *cell = console->pixels + row * CELL_HEIGHT * console->stride
                           + col * CELL_WIDTH;
  for (size_t y = 0; y < CELL_HEIGHT; ++y) {
    uint8_t bits;
    if (extended)
      bits = glyph[y * OEM_GLYPH_HEIGHT / CELL_HEIGHT];
    else
      bits = y == 0 || y == CELL_HEIGHT - 1 ? 0 : glyph[(y - 1) / 2];
    for (size_t x = 0; x < CELL_WIDTH; ++x) {
      uint32_t color = (bits & (first_bit >> x)) ? console->foreground : 0;
      cell[y * console->stride + x] = color;
    }
  }
}

static void put_cell(struct x86_text_console *console, size_t row, size_t col, uint8_t ch) {
  if (console->cells[row][col] == ch)
    return;
  console->cells[row][col] = ch;
  if (console->visible) paint_cell(console, row, col, ch);
}

void x86_text_console_show(struct x86_text_console *console) {
  if (!console->pixels || console->visible)
    return;
  for (size_t row = 0; row < console->rows; ++row)
    for (size_t col = 0; col < console->columns; ++col)
      paint_cell(console, row, col, console->cells[row][col]);
  console->visible = true;
}

static void next_row(struct x86_text_console *console) {
  console->column = 0;
  if (console->row + 1 < console->rows) {
    ++console->row;
    return;
  }
  /* Scroll the RAM shadow and redraw changed cells without reading video memory. */
  for (size_t row = 0; row < console->rows; ++row) {
    const uint8_t *next = row + 1 < console->rows ? console->cells[row + 1] : NULL;
    for (size_t col = 0; col < console->columns; ++col)
      put_cell(console, row, col, next ? next[col] : ' ');
  }
}

void x86_text_console_write(struct x86_text_console *console, const char *text, size_t length) {
  if (!console->pixels)
    return;
  for (size_t i = 0; i < length; ++i) {
    uint8_t ch = (uint8_t)text[i];
    switch (ch) {
    case '\n':
      next_row(console);
      break;
    case '\r':
      console->column = 0;
      break;
    case '\b':
      if (console->column) --console->column;
      else if (console->row) {
        --console->row;
        console->column = console->columns - 1;
      }
      break;
    case '\t': {
      size_t stop = (console->column + 8) & ~(size_t)7;
      console->column = stop < console->columns ? stop : console->columns - 1;
      break;
    }
    default:
      if (ch < ' ' || ch == 127)
        break;
      if (console->column == console->columns)
        next_row(console);
      put_cell(console, console->row, console->column++, ch);
    }
  }
}
