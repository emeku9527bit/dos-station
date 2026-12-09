/* SPDX-License-Identifier: BSD-2-Clause */
#include "../native_v2_display.h"
#include "menu_font.h"

enum { DESIGN_WIDTH = 640, DESIGN_HEIGHT = 400 };
enum { LATER, AUTOSTART, NEVER, CHOICE_COUNT, NO_PROMPT = -1 };

struct box { uint32_t left, top, right, bottom, color; };
struct tile { uint32_t left, top, right, bottom; uint32_t *pixels; };

static const char *const choices[CHOICE_COUNT] = {
  "1  Добавить позже\n", "2  Добавить в автозапуск\n", "3  Больше не спрашивать и не добавлять\n",
};
static const char confirm[] = "Enter\n";
static const char config_path[] = "B:\\DESKTOP.CFG";
static const char config_values[CHOICE_COUNT][sizeof("autostart=later\n")] = {
  "autostart=later\n", "autostart=start\n", "autostart=never\n",
};

/* Coordinates in the design canvas, in back-to-front order. */
static const struct box scene[] = {
  {  0,   0, 640, 400, 0x112730}, /* desktop */
  {  0,   0, 640,  31, 0x193b45},
  {  0,  31, 640,  33, 0x2b5360},
  { 23,  11,  36,  23, 0x60dbc5},
  { 42,  14,  66,  20, 0x44727d},
  {592,  13, 601,  21, 0x70dec9},
  {609,  13, 617,  21, 0x44727d},
  { 89,  67, 560, 329, 0x0a1c24}, /* work area and shadow */
  { 82,  60, 552, 321, 0x416b77},
  { 84,  62, 550, 319, 0x19313b},
  { 84,  62, 550,  89, 0x234955},
  { 97,  72, 107,  79, 0x72dac7},
  {115,  73, 154,  78, 0x477783},
  {523,  72, 537,  79, 0x477783},
  { 98, 101, 181, 304, 0x142832}, /* side rail */
  {109, 115, 169, 142, 0x285961},
  {118, 124, 127, 133, 0x73ddc6},
  {134, 126, 158, 131, 0x558c92},
  {118, 157, 158, 162, 0x386673},
  {118, 176, 151, 181, 0x386673},
  {193, 101, 538, 304, 0x142a35}, /* illustration canvas */
  {249, 291, 419, 294, 0x284855},
  {224, 347, 416, 379, 0x2b5461}, /* dock */
  {226, 349, 414, 377, 0x1d3c48},
  {249, 356, 265, 370, 0x5bd5be},
  {290, 356, 306, 370, 0x7aa4e7},
  {333, 356, 349, 370, 0xcfb4ef},
  {375, 356, 391, 370, 0x778ca4},
};

struct trapezoid {
  uint32_t top, bottom, left_top, right_top, left_bottom, right_bottom, color;
};

static const struct trapezoid cube[] = {
  {105, 149, 334, 334, 248, 420, 0x71e2cc},
  {149, 193, 248, 420, 334, 334, 0x71e2cc},
  {149, 193, 248, 248, 248, 334, 0x399eaa},
  {149, 193, 420, 420, 334, 420, 0x4165a5},
  {193, 233, 248, 334, 248, 334, 0x399eaa},
  {193, 233, 334, 420, 334, 420, 0x4165a5},
  {233, 277, 248, 334, 334, 334, 0x399eaa},
  {233, 277, 334, 420, 334, 334, 0x4165a5},
};

static uint32_t min(uint32_t a, uint32_t b) { return a < b ? a : b; }
static uint32_t max(uint32_t a, uint32_t b) { return a > b ? a : b; }

static uint32_t scale(uint32_t coordinate, uint32_t extent, uint32_t design_extent)
{
  return (uint64_t)coordinate * extent / design_extent;
}

static void span(const struct tile *tile, uint32_t y, uint32_t left, uint32_t right,
                 uint32_t color)
{
  left = max(left, tile->left);
  right = min(right, tile->right);
  if (left >= right) return;
  uint32_t *row = tile->pixels + (y - tile->top) * (tile->right - tile->left);
  for (uint32_t x = left; x < right; ++x) row[x - tile->left] = color;
}

static void menu_box(const struct tile *tile, uint32_t width, uint32_t height, struct box box)
{
  uint32_t top = scale(box.top, height, DESIGN_HEIGHT);
  uint32_t bottom = scale(box.bottom, height, DESIGN_HEIGHT);
  if (top >= tile->bottom || bottom <= tile->top)
    return;
  uint32_t left = scale(box.left, width, DESIGN_WIDTH);
  uint32_t right = scale(box.right, width, DESIGN_WIDTH);
  for (uint32_t y = max(tile->top, top); y < min(tile->bottom, bottom); ++y)
    span(tile, y, left, right, box.color);
}

static void draw_menu_label(const struct tile *tile, uint32_t width, uint32_t height,
                            const char *text, uint32_t x, uint32_t top)
{
  if (scale(top, height, DESIGN_HEIGHT) >= tile->bottom ||
      scale(top + 14, height, DESIGN_HEIGHT) <= tile->top)
    return;
  const unsigned char *label = (const unsigned char *)text;
  while (*label && *label != '\n') {
    uint16_t code = *label++;
    if (code >= 0xc0)
      code = ((code & 0x1f) << 6) | (*label++ & 0x3f);
    for (size_t g = 0; g < sizeof(menu_glyphs) / sizeof(*menu_glyphs); ++g) {
      if (menu_glyphs[g].code != code)
        continue;
      for (uint32_t row = 0; row < 7; ++row) {
        uint32_t y = top + row * 2;
        for (uint32_t col = 0; col < 5; ++col)
          if (menu_glyphs[g].rows[row] & (16u >> col))
            menu_box(tile, width, height,
                     (struct box){x + col * 2, y, x + col * 2 + 2, y + 2, 0xe0f1f2});
      }
      break;
    }
    x += 12;
  }
}

static void draw_menu(const struct tile *tile, uint32_t width, uint32_t height, int selected)
{
  const uint32_t row_left = 79, row_right = DESIGN_WIDTH - row_left;
  menu_box(tile, width, height, (struct box){64, 99, 576, 319, 0x416b77});
  menu_box(tile, width, height, (struct box){66, 101, 574, 317, 0x142a35});
  for (int i = 0; i < CHOICE_COUNT; ++i) {
    uint32_t top = 115 + i * 60;
    uint32_t color = i == selected ? 0x2f6570 : 0x193b45;
    menu_box(tile, width, height, (struct box){row_left, top, row_right, top + 50, color});
    draw_menu_label(tile, width, height, choices[i], row_left + 14, top + 18);
  }
  draw_menu_label(tile, width, height, confirm, 496, 294);
}

static uint32_t interpolate(uint32_t first, uint32_t last, uint32_t row, uint32_t rows)
{
  return ((uint64_t)first * (rows - row) + (uint64_t)last * row) / rows;
}

static void draw(const struct tile *tile, const struct box *layout, uint32_t width, uint32_t height)
{
  for (size_t i = 0; i < sizeof(scene) / sizeof(*scene); ++i) {
    const struct box *box = &layout[i];
    const uint32_t bottom = min(box->bottom, tile->bottom);
    for (uint32_t y = max(box->top, tile->top); y < bottom; ++y)
      span(tile, y, box->left, box->right, box->color);
  }
  for (size_t i = 0; i < sizeof(cube) / sizeof(*cube); ++i) {
    const struct trapezoid *face = &cube[i];
    const uint32_t top = scale(face->top, height, DESIGN_HEIGHT);
    const uint32_t bottom = scale(face->bottom, height, DESIGN_HEIGHT);
    for (uint32_t y = max(top, tile->top); y < min(bottom, tile->bottom); ++y) {
      const uint32_t left = interpolate(face->left_top, face->left_bottom, y - top, bottom - top);
      const uint32_t right = interpolate(face->right_top, face->right_bottom, y - top, bottom - top);
      span(tile, y, scale(left, width, DESIGN_WIDTH), scale(right, width, DESIGN_WIDTH), face->color);
    }
  }
}

static int present(uint64_t handle, const NATIVE_V2_RECORD(display_info_reply) *display, int selected)
{
  struct box layout[sizeof(scene) / sizeof(*scene)];
  for (size_t i = 0; i < sizeof(scene) / sizeof(*scene); ++i) {
    layout[i] = (struct box){
      scale(scene[i].left, display->width, DESIGN_WIDTH),
      scale(scene[i].top, display->height, DESIGN_HEIGHT),
      scale(scene[i].right, display->width, DESIGN_WIDTH),
      scale(scene[i].bottom, display->height, DESIGN_HEIGHT), scene[i].color,
    };
  }
  uint32_t pixels[DISPLAY_TILE_PIXELS];
  for (uint32_t x = 0; x < display->width;) {
    const uint32_t width = min(display->width - x, DISPLAY_TILE_PIXELS);
    for (uint32_t y = 0; y < display->height;) {
      const uint32_t height = min(display->height - y, DISPLAY_TILE_PIXELS / width);
      const struct tile tile = {x, y, x + width, y + height, pixels};
      draw(&tile, layout, display->width, display->height);
      if (selected != NO_PROMPT)
        draw_menu(&tile, display->width, display->height, selected);
      int result = present_tile(handle, pixels, x, y, width, height);
      if (result) return result;
      y += height;
    }
    x += width;
  }
  return 0;
}

static int load_choice(int *choice)
{
  NATIVE_V2_RECORD(open_reply) file;
  int result = open_file(config_path, sizeof(config_path) - 1, NATIVE_V2_CONST(OPEN_READ), &file);
  if (result == ERR(NOENT)) return 0;
  if (result) return result;
  char bytes[sizeof(config_values[0])];
  NATIVE_V2_RECORD(read_reply) io;
  result = read_bytes(file.handle, bytes, sizeof(bytes), &io);
  if (!result && io.error) result = -(int32_t)io.error;
  result = close_handle(file.handle, result);
  if (result || (!io.transferred && io.io_flags == NATIVE_V2_CONST(IO_EOF))) return result;
  if (io.transferred != sizeof(bytes) - 1 || io.io_flags) return ERR(INVALID);
  for (int i = 0; i < CHOICE_COUNT; ++i) {
    size_t j = 0;
    while (j < sizeof(bytes) - 1 && bytes[j] == config_values[i][j]) ++j;
    if (j == sizeof(bytes) - 1) {
      *choice = i;
      return 0;
    }
  }
  return ERR(INVALID);
}

static int save_choice(int choice)
{
  NATIVE_V2_RECORD(open_reply) file;
  int result = open_file(config_path, sizeof(config_path) - 1,
                         NATIVE_V2_CONST(OPEN_WRITE) | NATIVE_V2_CONST(OPEN_CREATE), &file);
  if (result) return result;
  result = write_bytes(file.handle, config_values[choice], sizeof(config_values[choice]) - 1);
  return close_handle(file.handle, result);
}

static int choose(uint64_t display_handle, const NATIVE_V2_RECORD(display_info_reply) *display)
{
  NATIVE_V2_RECORD(open_reply) console;
  int result = open_console(NATIVE_V2_CONST(CONSOLE_READ) | NATIVE_V2_CONST(CONSOLE_WRITE), &console);
  if (result) return result;
  int selected = LATER;
  unsigned char key;
  NATIVE_V2_RECORD(read_reply) io;
  /* Start the foreground input window before drawing the first frame.
   * Keep a byte already in the queue for the choice loop. */
  result = read_bytes(console.handle, &key, 1, &io);
  if (!result) result = present(display_handle, display, selected);
  for (int i = 0; !result && i < CHOICE_COUNT; ++i) {
    size_t length = 0;
    while (choices[i][length]) ++length;
    result = write_bytes(console.handle, choices[i], length);
  }
  if (!result) result = write_bytes(console.handle, confirm, sizeof(confirm) - 1);
  while (!result) {
    if (io.transferred == 1 && !io.error && !io.io_flags) {
      if (key == '\r' || key == '\n') {
        result = save_choice(selected);
        break;
      }
      if (key >= '1' && key <= '3' && key - '1' != selected) {
        selected = key - '1';
        result = present(display_handle, display, selected);
      }
    } else if (io.transferred || io.error != NATIVE_V2_CONST(ERROR_AGAIN) || io.io_flags) {
      result = ERR(IO);
      break;
    }
    if (!result) result = read_bytes(console.handle, &key, 1, &io);
  }
  return close_handle(console.handle, result);
}

static int check_services(void)
{
  static const uint32_t ids[] = {
    NATIVE_V2_CONST(SYS_DISPLAY_LIST), NATIVE_V2_CONST(SYS_DISPLAY_OPEN),
    NATIVE_V2_CONST(SYS_DISPLAY_INFO), NATIVE_V2_CONST(SYS_DISPLAY_PRESENT),
  };
  for (size_t i = 0; i < sizeof(ids) / sizeof(*ids); ++i) {
    const NATIVE_V2_RECORD(query_request) request = {NATIVE_V2_HEADER(query_request), ids[i], 0};
    NATIVE_V2_RECORD(query_reply) reply;
    int result = native_v2_call(NATIVE_V2_CONST(SYS_ABI_QUERY), &request, sizeof(request), &reply, sizeof(reply));
    if (result) return result;
    if (!reply.supported || reply.record_version != NATIVE_V2_CONST(WIRE_VERSION) ||
        (ids[i] == NATIVE_V2_CONST(SYS_DISPLAY_PRESENT) && reply.max_buffer < DISPLAY_TILE_PIXELS * sizeof(uint32_t)))
      return -(int32_t)NATIVE_V2_CONST(ERROR_NOT_SUPPORTED);
  }
  return 0;
}

int main(int argc, char **argv)
{
  (void)argc;
  (void)argv;
  int result = check_services();
  if (result) return result;
  NATIVE_V2_RECORD(open_reply) handle;
  NATIVE_V2_RECORD(display_info_reply) display;
  result = open_display(&handle, &display);
  if (result) return result;

  int choice = LATER;
  result = load_choice(&choice);
  if (!result && choice == LATER) result = choose(handle.handle, &display);
  if (!result) result = present(handle.handle, &display, NO_PROMPT);
  return close_handle(handle.handle, result);
}
