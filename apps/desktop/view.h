/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef ELF_DOS_DESKTOP_VIEW_H
#define ELF_DOS_DESKTOP_VIEW_H

#include "../../sdk/common/ui/ascii_font.h"
#include "../native_v2_display.h"
#include "menu_font.h"

enum { WIDTH = 640, HEIGHT = 480, FILE_ROWS = 11, TEXT_ROWS = 15, TEXT_COLS = 39 };
enum { LATER, AUTOSTART, NEVER, CHOICE_COUNT };
enum panel { HOME, FILES, PREVIEW, MESSAGE, AUTOSTART_PROMPT };
enum shortcut { BROWSE, PROGRAMS, TEXT_VIEWER, PICTURES, FILEMAN, EXIT, SHORTCUT_COUNT };
enum file_kind { OTHER, EXECUTABLE, TEXT, PICTURE };

static const char *const titles[SHORTCUT_COUNT] = {
  "Files on B:", "Run program", "Text viewer", "Pictures", "Fileman", "Exit to DOS"
};
static const char *const choices[CHOICE_COUNT] = {
  "1  Добавить позже", "2  Добавить в автозапуск", "3  Больше не спрашивать и не добавлять"
};

struct desktop_file { char name[13]; enum file_kind kind; };

struct desktop {
  uint64_t display, console, pointer;
  int pointer_x, pointer_y;
  bool pointer_down;
  enum panel panel, underneath;
  enum shortcut focus, filter;
  int choice;
  unsigned count, selected, first;
  const char *message;
  struct desktop_file files[512]; /* Maximum root entries on the mounted FAT16 volume. */
  char text[TEXT_ROWS][TEXT_COLS + 1];
  bool truncated;
};

struct rect { int x, y, w, h; };
struct tile { struct rect area; uint32_t *pixels; };

enum {
  INK = 0x10192f, SHADOW = 0x20234d, BLUE = 0x3946a0, ACTIVE = 0x242f78,
  TEAL = 0x59c5ba, PALE = 0xa8f1e1, PAPER = 0xf3f1d9, WHITE = 0xffffff,
  GOLD = 0xf6cb65, GOLD_EDGE = 0xb67746, PINK = 0xf38fb8, SKY = 0x8cd9f3
};

static const struct rect dialog = {68, 52, 504, 376};
static const struct rect dialog_damage = {68, 52, 512, 384};
static const struct rect close_button = {534, 59, 28, 23};
static const struct rect notice_button = {242, 262, 156, 26};
static const struct rect toolbar[] = {{232, 7, 96, 26}, {334, 7, 96, 26}, {532, 7, 96, 26}};

static struct rect shortcut_rect(unsigned index)
{
  return (struct rect){30 + (int)(index % 2) * 302, 70 + (int)(index / 2) * 105, 278, 72};
}

static struct rect row_rect(unsigned row)
{
  return (struct rect){84, 100 + (int)row * 27, 472, 25};
}

static int min(int a, int b) { return a < b ? a : b; }
static int max(int a, int b) { return a > b ? a : b; }

static bool contains(struct rect r, int x, int y)
{
  return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static struct rect cursor_rect(const struct desktop *ui)
{
  return (struct rect){ui->pointer_x, ui->pointer_y, min(12, WIDTH - ui->pointer_x),
                       min(16, HEIGHT - ui->pointer_y)};
}

static void fill(const struct tile *t, struct rect r, uint32_t color)
{
  int left = max(r.x, t->area.x), right = min(r.x + r.w, t->area.x + t->area.w);
  int top = max(r.y, t->area.y), bottom = min(r.y + r.h, t->area.y + t->area.h);
  if (left >= right || top >= bottom) return;
  for (int y = top; y < bottom; ++y) {
    uint32_t *row = t->pixels + (y - t->area.y) * t->area.w + (left - t->area.x);
    for (int x = left; x < right; ++x) *row++ = color;
  }
}

static void label(const struct tile *t, int x, int y, const char *string, uint32_t color)
{
  if (y + 14 <= t->area.y || y >= t->area.y + t->area.h) return;
  const unsigned char *text = (const unsigned char *)string;
  while (*text && x < t->area.x + t->area.w) {
    unsigned code = *text++;
    if (code >= 0xc0 && *text) code = ((code & 0x1f) << 6) | (*text++ & 0x3f);
    if (x + 10 > t->area.x) {
      const uint8_t *rows = NULL;
      if (code >= ' ' && code <= '~') rows = ascii_glyphs[code - ' '];
      else for (size_t i = 0; i < sizeof(menu_glyphs) / sizeof(*menu_glyphs); ++i)
        if (menu_glyphs[i].code == code) { rows = menu_glyphs[i].rows; break; }
      if (rows)
        for (int row = 0; row < ASCII_GLYPH_HEIGHT; ++row)
          for (int col = 0; col < ASCII_GLYPH_WIDTH; ++col)
            if (rows[row] & (16u >> col))
              fill(t, (struct rect){x + col * 2, y + row * 2, 2, 2}, color);
    }
    x += 12;
  }
}

static void bevel(const struct tile *t, struct rect r, uint32_t color)
{
  fill(t, r, INK);
  fill(t, (struct rect){r.x + 1, r.y + 1, r.w - 3, r.h - 3}, WHITE);
  fill(t, (struct rect){r.x + 3, r.y + 3, r.w - 5, r.h - 5}, color);
}

static void button(const struct tile *t, struct rect r, const char *text)
{
  bevel(t, r, TEAL);
  label(t, r.x + 8, r.y + (r.h - 14) / 2, text, INK);
}

static void icon(const struct tile *t, int x, int y, enum shortcut kind)
{
  if (kind == BROWSE || kind == FILEMAN) {
    fill(t, (struct rect){x, y + 10, 44, 32}, INK);
    fill(t, (struct rect){x + 2, y + 12, 18, 6}, GOLD_EDGE);
    fill(t, (struct rect){x + 2, y + 18, 40, 22}, GOLD_EDGE);
    fill(t, (struct rect){x + 4, y + 21, 36, 17}, GOLD);
    fill(t, (struct rect){x + 4, y + 21, 34, 2}, WHITE);
    if (kind == FILEMAN) {
      fill(t, (struct rect){x + 18, y + 25, 15, 8}, INK);
      fill(t, (struct rect){x + 20, y + 27, 11, 4}, TEAL);
    }
    return;
  }
  if (kind == TEXT_VIEWER) {
    fill(t, (struct rect){x + 8, y + 3, 31, 41}, INK);
    fill(t, (struct rect){x + 10, y + 5, 27, 37}, PAPER);
    fill(t, (struct rect){x + 30, y + 5, 7, 8}, SKY);
    for (int line = 0; line < 4; ++line)
      fill(t, (struct rect){x + 15, y + 17 + line * 5, line == 3 ? 12 : 17, 2}, INK);
    return;
  }
  if (kind == PICTURES) {
    bevel(t, (struct rect){x, y + 5, 44, 37}, SKY);
    fill(t, (struct rect){x + 29, y + 11, 7, 7}, GOLD);
    fill(t, (struct rect){x + 5, y + 30, 36, 8}, ACTIVE);
    fill(t, (struct rect){x + 11, y + 23, 14, 8}, ACTIVE);
    fill(t, (struct rect){x + 15, y + 19, 6, 5}, ACTIVE);
    return;
  }
  bevel(t, (struct rect){x, y + 6, 44, 31}, INK);
  fill(t, (struct rect){x + 6, y + 11, 32, 21}, SHADOW);
  if (kind == PROGRAMS) {
    for (int col = 0; col < 7; ++col)
      fill(t, (struct rect){x + 17 + col, y + 14 + col, 1, 13 - col * 2}, TEAL);
  } else {
    label(t, x + 11, y + 14, ">", PINK);
    fill(t, (struct rect){x + 23, y + 26, 10, 2}, PAPER);
  }
  fill(t, (struct rect){x + 17, y + 37, 10, 3}, PAPER);
  fill(t, (struct rect){x + 10, y + 40, 24, 3}, PAPER);
}

static void draw_home(const struct tile *t, const struct desktop *ui)
{
  fill(t, t->area, BLUE);
  fill(t, (struct rect){0, 0, WIDTH, 40}, INK);
  fill(t, (struct rect){0, 40, WIDTH, 2}, PALE);
  label(t, 20, 13, "DOS Station", PAPER);
  button(t, toolbar[0], "Files");
  button(t, toolbar[1], "Run...");
  button(t, toolbar[2], "Exit");
  for (unsigned i = 0; i < SHORTCUT_COUNT; ++i) {
    struct rect r = shortcut_rect(i);
    if (i == (unsigned)ui->focus) {
      fill(t, r, PALE);
      fill(t, (struct rect){r.x + 2, r.y + 2, r.w - 4, r.h - 4}, ACTIVE);
    }
    icon(t, r.x + 12, r.y + 12, (enum shortcut)i);
    label(t, r.x + 69, r.y + 29, titles[i], WHITE);
  }
  fill(t, (struct rect){0, 444, WIDTH, 2}, PALE);
  fill(t, (struct rect){0, 446, WIDTH, 34}, INK);
  label(t, 20, 456, ui->pointer ? "Arrows  Select    Click / Enter  Open    Esc  Exit"
                               : "Arrows / Tab  Select     Enter  Open     Esc  Exit", PAPER);
}

static void window(const struct tile *t, const char *title)
{
  fill(t, (struct rect){dialog.x + 8, dialog.y + 8, dialog.w, dialog.h}, SHADOW);
  bevel(t, dialog, PAPER);
  fill(t, (struct rect){dialog.x + 3, dialog.y + 3, dialog.w - 5, 32}, TEAL);
  label(t, 84, 64, title, INK);
  button(t, close_button, "X");
}

static void draw_files(const struct tile *t, const struct desktop *ui)
{
  static const char *const kinds[] = {"FILE", "ELF", "TEXT", "IMAGE"};
  window(t, titles[ui->filter]);
  fill(t, (struct rect){84, 93, 472, 1}, SHADOW);
  if (!ui->count) label(t, 98, 111, "No matching files on B:", INK);
  for (unsigned row = 0; row < FILE_ROWS && ui->first + row < ui->count; ++row) {
    unsigned index = ui->first + row;
    struct rect r = row_rect(row);
    bool selected = index == ui->selected;
    uint32_t marker = GOLD_EDGE;
    if (ui->files[index].kind == EXECUTABLE) marker = TEAL;
    if (ui->files[index].kind == PICTURE) marker = PINK;
    if (ui->files[index].kind == TEXT) marker = SKY;
    if (selected) fill(t, r, ACTIVE);
    fill(t, (struct rect){r.x + 9, r.y + 8, 8, 8}, marker);
    label(t, r.x + 25, r.y + 6, ui->files[index].name, selected ? WHITE : INK);
    label(t, r.x + 360, r.y + 6, kinds[ui->files[index].kind], selected ? PALE : ACTIVE);
  }
  if (ui->first) label(t, 88, 405, "^", INK);
  if (ui->first + FILE_ROWS < ui->count) label(t, 108, 405, "v", INK);
  label(t, 154, 405, "Enter  Open    Esc  Back", INK);
}

static void draw_panel(const struct tile *t, const struct desktop *ui, enum panel panel)
{
  if (panel == FILES) {
    draw_files(t, ui);
  } else if (panel == PREVIEW) {
    window(t, ui->files[ui->selected].name);
    for (int row = 0; row < TEXT_ROWS; ++row)
      label(t, 86, 102 + row * 19, ui->text[row], INK);
    label(t, 86, 405, ui->truncated ? "First page only       Esc  Back" : "Esc  Back", INK);
  } else if (panel == MESSAGE) {
    const struct rect notice = {104, 175, 432, 129};
    fill(t, (struct rect){112, 183, 432, 129}, SHADOW);
    bevel(t, notice, PAPER);
    fill(t, (struct rect){107, 178, 427, 29}, TEAL);
    label(t, 118, 185, "DOS Station", INK);
    label(t, 118, 222, ui->message, INK);
    button(t, notice_button, "OK");
  } else if (panel == AUTOSTART_PROMPT) {
    window(t, "DESKTOP.CFG");
    for (int i = 0; i < CHOICE_COUNT; ++i) {
      int y = 120 + i * 76;
      fill(t, (struct rect){84, y, 472, 50}, i == ui->choice ? ACTIVE : TEAL);
      label(t, 92, y + 18, choices[i], i == ui->choice ? WHITE : INK);
    }
    label(t, 468, 405, "Enter", INK);
  }
}

static void draw_cursor(const struct tile *t, const struct desktop *ui)
{
  /* The tip is the target of the click. */
  int x = ui->pointer_x, y = ui->pointer_y;
  for (int row = 0; row < 12; ++row) {
    int width = row < 10 ? row + 1 : 7;
    fill(t, (struct rect){x, y + row, width, 1}, INK);
    if (row >= 3 && row <= 9) fill(t, (struct rect){x + 1, y + row, width - 3, 1}, WHITE);
  }
  fill(t, (struct rect){x + 4, y + 10, 4, 5}, INK);
  fill(t, (struct rect){x + 5, y + 10, 2, 4}, WHITE);
}

static int repaint(const struct desktop *ui, struct rect area)
{
  uint32_t pixels[DISPLAY_TILE_PIXELS];
  for (int y = area.y; y < area.y + area.h; y += 8) {
    for (int x = area.x; x < area.x + area.w; x += 128) {
      const struct tile t = {{x, y, min(128, area.x + area.w - x),
                                    min(8, area.y + area.h - y)}, pixels};
      draw_home(&t, ui);
      if (ui->panel == MESSAGE) draw_panel(&t, ui, ui->underneath);
      draw_panel(&t, ui, ui->panel);
      if (ui->pointer) draw_cursor(&t, ui);
      int result = present_tile(ui->display, pixels, x, y, t.area.w, t.area.h);
      if (result) return result;
    }
  }
  return 0;
}

#endif
