/* SPDX-License-Identifier: BSD-2-Clause */
#include "text_console.h"
#include <string.h>
#include "oem_font.h"

enum { CELL_WIDTH = 8, CELL_HEIGHT = 16, GLYPH_HEIGHT = 7 };

/* Original 5x7 printable ASCII glyphs, with the leftmost dot in bit 4. */
static const uint8_t glyphs[95][GLYPH_HEIGHT] = {
  [' ' - ' '] = {0,0,0,0,0,0,0},
  ['!' - ' '] = {4,4,4,4,4,0,4},
  ['"' - ' '] = {10,10,10,0,0,0,0},
  ['#' - ' '] = {10,10,31,10,31,10,10},
  ['$' - ' '] = {4,15,20,14,5,30,4},
  ['%' - ' '] = {24,25,2,4,8,19,3},
  ['&' - ' '] = {12,18,20,8,21,18,13},
  ['\'' - ' '] = {4,4,8,0,0,0,0},
  ['(' - ' '] = {2,4,8,8,8,4,2},
  [')' - ' '] = {8,4,2,2,2,4,8},
  ['*' - ' '] = {0,4,21,14,21,4,0},
  ['+' - ' '] = {0,4,4,31,4,4,0},
  [',' - ' '] = {0,0,0,0,0,4,8},
  ['-' - ' '] = {0,0,0,31,0,0,0},
  ['.' - ' '] = {0,0,0,0,0,0,4},
  ['/' - ' '] = {1,2,2,4,8,8,16},
  ['0' - ' '] = {14,17,19,21,25,17,14},
  ['1' - ' '] = {4,12,4,4,4,4,14},
  ['2' - ' '] = {14,17,1,6,8,16,31},
  ['3' - ' '] = {30,1,1,14,1,1,30},
  ['4' - ' '] = {2,6,10,18,31,2,2},
  ['5' - ' '] = {31,16,16,30,1,1,30},
  ['6' - ' '] = {6,8,16,30,17,17,14},
  ['7' - ' '] = {31,1,2,4,4,8,8},
  ['8' - ' '] = {14,17,17,14,17,17,14},
  ['9' - ' '] = {14,17,17,15,1,2,12},
  [':' - ' '] = {0,0,4,0,0,4,0},
  [';' - ' '] = {0,0,4,0,0,4,8},
  ['<' - ' '] = {2,4,8,16,8,4,2},
  ['=' - ' '] = {0,0,31,0,31,0,0},
  ['>' - ' '] = {8,4,2,1,2,4,8},
  ['?' - ' '] = {14,17,1,2,4,0,4},
  ['@' - ' '] = {14,17,23,21,23,16,14},
  ['A' - ' '] = {14,17,17,31,17,17,17},
  ['B' - ' '] = {30,17,17,30,17,17,30},
  ['C' - ' '] = {14,17,16,16,16,17,14},
  ['D' - ' '] = {28,18,17,17,17,18,28},
  ['E' - ' '] = {31,16,16,30,16,16,31},
  ['F' - ' '] = {31,16,16,30,16,16,16},
  ['G' - ' '] = {14,17,16,23,17,17,14},
  ['H' - ' '] = {17,17,17,31,17,17,17},
  ['I' - ' '] = {14,4,4,4,4,4,14},
  ['J' - ' '] = {7,2,2,2,2,18,12},
  ['K' - ' '] = {17,18,20,24,20,18,17},
  ['L' - ' '] = {16,16,16,16,16,16,31},
  ['M' - ' '] = {17,27,21,21,17,17,17},
  ['N' - ' '] = {17,25,21,19,17,17,17},
  ['O' - ' '] = {14,17,17,17,17,17,14},
  ['P' - ' '] = {30,17,17,30,16,16,16},
  ['Q' - ' '] = {14,17,17,17,21,18,13},
  ['R' - ' '] = {30,17,17,30,20,18,17},
  ['S' - ' '] = {15,16,16,14,1,1,30},
  ['T' - ' '] = {31,4,4,4,4,4,4},
  ['U' - ' '] = {17,17,17,17,17,17,14},
  ['V' - ' '] = {17,17,17,17,10,10,4},
  ['W' - ' '] = {17,17,17,21,21,27,17},
  ['X' - ' '] = {17,17,10,4,10,17,17},
  ['Y' - ' '] = {17,17,10,4,4,4,4},
  ['Z' - ' '] = {31,1,2,4,8,16,31},
  ['[' - ' '] = {14,8,8,8,8,8,14},
  ['\\' - ' '] = {16,8,8,4,2,2,1},
  [']' - ' '] = {14,2,2,2,2,2,14},
  ['^' - ' '] = {4,10,17,0,0,0,0},
  ['_' - ' '] = {0,0,0,0,0,0,31},
  ['`' - ' '] = {8,4,2,0,0,0,0},
  ['a' - ' '] = {0,0,14,1,15,17,15},
  ['b' - ' '] = {16,16,22,25,17,17,30},
  ['c' - ' '] = {0,0,14,17,16,17,14},
  ['d' - ' '] = {1,1,13,19,17,17,15},
  ['e' - ' '] = {0,0,14,17,31,16,14},
  ['f' - ' '] = {6,9,8,28,8,8,8},
  ['g' - ' '] = {0,14,17,17,15,1,14},
  ['h' - ' '] = {16,16,22,25,17,17,17},
  ['i' - ' '] = {4,0,12,4,4,4,14},
  ['j' - ' '] = {2,0,6,2,2,18,12},
  ['k' - ' '] = {16,16,18,20,24,20,18},
  ['l' - ' '] = {12,4,4,4,4,4,14},
  ['m' - ' '] = {0,0,26,21,21,21,21},
  ['n' - ' '] = {0,0,22,25,17,17,17},
  ['o' - ' '] = {0,0,14,17,17,17,14},
  ['p' - ' '] = {0,0,30,17,30,16,16},
  ['q' - ' '] = {0,0,15,17,15,1,1},
  ['r' - ' '] = {0,0,22,25,16,16,16},
  ['s' - ' '] = {0,0,15,16,14,1,30},
  ['t' - ' '] = {8,8,28,8,8,9,6},
  ['u' - ' '] = {0,0,17,17,17,19,13},
  ['v' - ' '] = {0,0,17,17,17,10,4},
  ['w' - ' '] = {0,0,17,17,21,21,10},
  ['x' - ' '] = {0,0,17,10,4,10,17},
  ['y' - ' '] = {0,0,17,17,15,1,14},
  ['z' - ' '] = {0,0,31,2,4,8,31},
  ['{' - ' '] = {6,8,8,16,8,8,6},
  ['|' - ' '] = {4,4,4,4,4,4,4},
  ['}' - ' '] = {12,2,2,1,2,2,12},
  ['~' - ' '] = {0,0,0,13,18,0,0},
};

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
  const uint8_t *glyph = extended ? oem_glyphs[ch - 128] : glyphs[ch - ' '];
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
