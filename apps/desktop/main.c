/* SPDX-License-Identifier: BSD-2-Clause */
#include <stdbool.h>
#include <bsd/dos_path.h>
#include "../native_v2_process.h"
#include "../../sdk/common/path/command_history.h"
#include "view.h"

static const char config_path[] = "B:\\DESKTOP.CFG";
static const char config_values[CHOICE_COUNT][sizeof("autostart=later\n")] = {
  "autostart=later\n", "autostart=start\n", "autostart=never\n",
};
static const struct rect screen_area = {0, 0, WIDTH, HEIGHT};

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

static bool equal(const char *first, const char *second)
{
  while (*first && *first == *second) { ++first; ++second; }
  return *first == *second;
}

static enum file_kind kind_of(const char *name)
{
  while (*name && *name != '.') ++name;
  if (equal(name, ".ELF")) return EXECUTABLE;
  if (equal(name, ".PPM")) return PICTURE;
  if (equal(name, ".TXT") || equal(name, ".CFG") || equal(name, ".INI") ||
      equal(name, ".LST") || equal(name, ".LOG") || equal(name, ".MD"))
    return TEXT;
  return OTHER;
}

static int load_files(struct desktop *ui)
{
  NATIVE_V2_RECORD(open_reply) directory;
  int result = bsd32_v2_dir_open("B:\\", 3, 0, &directory);
  if (result) return result;
  ui->count = 0;
  for (;;) {
    NATIVE_V2_RECORD(dir_entry) entries[16];
    NATIVE_V2_RECORD(dir_next_reply) reply;
    result = bsd32_v2_dir_next(directory.handle, entries, 16, sizeof(*entries), &reply);
    if (result) break;
    if (reply.count > 16 || (!reply.count && !reply.end)) { result = ERR(IO); break; }
    for (unsigned i = 0; i < reply.count; ++i) {
      char name[13];
      size_t bytes = entries[i].name_bytes;
      if (!bytes || bytes >= sizeof(name)) { result = ERR(IO); break; }
      for (size_t j = 0; j < bytes; ++j) name[j] = (char)entries[i].name[j];
      name[bytes] = 0;
      enum file_kind kind = kind_of(name);
      if ((ui->filter == PROGRAMS && kind != EXECUTABLE) ||
          (ui->filter == TEXT_VIEWER && kind != TEXT) ||
          (ui->filter == PICTURES && kind != PICTURE))
        continue;
      if (ui->count == sizeof(ui->files) / sizeof(*ui->files)) { result = ERR(LIMIT); break; }
      struct desktop_file *entry = &ui->files[ui->count++];
      for (size_t j = 0; j <= bytes; ++j) entry->name[j] = name[j];
      entry->kind = kind;
    }
    if (result || reply.end) break;
  }
  return close_handle(directory.handle, result);
}

static int load_preview(struct desktop *ui, const char *path, size_t length)
{
  NATIVE_V2_RECORD(open_reply) file;
  int result = open_file(path, length, NATIVE_V2_CONST(OPEN_READ), &file);
  if (result) return result;
  char bytes[TEXT_ROWS * (TEXT_COLS + 2) + 1];
  NATIVE_V2_RECORD(read_reply) io;
  result = read_bytes(file.handle, bytes, sizeof(bytes), &io);
  if (!result && io.error) result = -(int32_t)io.error;
  result = close_handle(file.handle, result);
  if (result) return result;
  if (io.transferred > sizeof(bytes) ||
      (io.io_flags && (io.transferred || io.io_flags != NATIVE_V2_CONST(IO_EOF))))
    return ERR(IO);

  for (int row = 0; row < TEXT_ROWS; ++row) ui->text[row][0] = 0;
  int row = 0, col = 0;
  size_t pos = 0;
  while (pos < io.transferred && row < TEXT_ROWS) {
    unsigned char ch = (unsigned char)bytes[pos];
    if (ch == '\r' || ch == '\n') {
      ++pos;
      if (ch == '\r' && pos < io.transferred && bytes[pos] == '\n') ++pos;
      ++row;
      col = 0;
    } else if (col == TEXT_COLS) {
      ++row;
      col = 0;
    } else {
      ++pos;
      ui->text[row][col++] = ch == '\t' ? ' ' : ch >= ' ' && ch <= '~' ? (char)ch : '.';
      ui->text[row][col] = 0;
    }
  }
  ui->truncated = pos < io.transferred;
  return 0;
}

static void notice(struct desktop *ui, const char *message)
{
  ui->underneath = ui->panel;
  ui->panel = MESSAGE;
  ui->message = message;
}

static void launch(struct desktop *ui, const char *path, size_t length, const char *argument)
{
  if (equal(path, "B:\\DESKTOP.ELF")) {
    notice(ui, "Desktop is already open");
    return;
  }
  const char *const args[] = {argument};
  NATIVE_V2_RECORD(process_wait_reply) child;
  int result = run_image(path, length, args, argument ? 1 : 0, &child);
  if (result == ERR(POLICY)) notice(ui, "ElfTrust refused this program");
  else if (result) notice(ui, "Could not start program");
  else if (child.kind != NATIVE_V2_CONST(EXIT_NORMAL) || child.status)
    notice(ui, "Program returned an error");
}

static void open_selected(struct desktop *ui)
{
  if (!ui->count) return;
  const struct desktop_file *file = &ui->files[ui->selected];
  char path[BSD_DOS_PATH_CAPACITY];
  size_t length = bsd_dos_path(file->name, path);
  if (length <= 3) {
    notice(ui, "Invalid FAT16 file name");
    return;
  }
  switch (file->kind) {
  case EXECUTABLE: launch(ui, path, length, NULL); break;
  case TEXT:
    if (load_preview(ui, path, length)) notice(ui, "Could not read file");
    else ui->panel = PREVIEW;
    break;
  case PICTURE: launch(ui, "B:\\VIDEO.ELF", sizeof("B:\\VIDEO.ELF") - 1, path); break;
  default: notice(ui, "No viewer for this file"); break;
  }
}

static bool open_shortcut(struct desktop *ui)
{
  if (ui->focus == EXIT) return true;
  if (ui->focus == FILEMAN) {
    launch(ui, "B:\\FILEMAN.ELF", sizeof("B:\\FILEMAN.ELF") - 1, NULL);
    return false;
  }
  ui->filter = ui->focus;
  ui->first = ui->selected = 0;
  if (load_files(ui)) notice(ui, "Could not list drive B:");
  else ui->panel = FILES;
  return false;
}

static void back(struct desktop *ui)
{
  if (ui->panel == MESSAGE) ui->panel = ui->underneath;
  else if (ui->panel == PREVIEW) ui->panel = FILES;
  else ui->panel = HOME;
}

static void scroll_files(struct desktop *ui, int delta)
{
  if (!ui->count) return;
  ui->selected = (unsigned)max(0, min((int)ui->count - 1, (int)ui->selected + delta));
  if (ui->selected < ui->first) ui->first = ui->selected;
  if (ui->selected >= ui->first + FILE_ROWS) ui->first = ui->selected - FILE_ROWS + 1;
}

static int next_key(uint64_t console, int *key)
{
  const NATIVE_V2_RECORD(wait_item) item = {
    NATIVE_V2_HEADER(wait_item), console, NATIVE_V2_CONST(WAIT_READABLE), 0,
  };
  uint64_t deadline = UINT64_MAX;
  enum command_escape escape = COMMAND_TEXT;
  for (;;) {
    NATIVE_V2_RECORD(wait_many_reply) ready;
    int result = bsd32_v2_wait_many(&item, 1, deadline, &ready);
    if (result == ERR(TIMEOUT) && escape != COMMAND_TEXT) { *key = '\033'; return 0; }
    if (result) return result;
    unsigned char byte;
    NATIVE_V2_RECORD(read_reply) io;
    result = read_bytes(console, &byte, 1, &io);
    if (result) return result;
    if (io.error == NATIVE_V2_CONST(ERROR_AGAIN)) continue;
    if (io.error) return -(int32_t)io.error;
    if (io.transferred != 1 || io.io_flags) return ERR(IO);
    *key = command_input_key(&escape, byte);
    if (*key) return 0;
    if (escape == COMMAND_TEXT) deadline = UINT64_MAX;
    else if (byte == '\033') {
      const NATIVE_V2_RECORD(clock_get_request) clock = {
        NATIVE_V2_HEADER(clock_get_request), NATIVE_V2_CONST(CLOCK_MONOTONIC), 0
      };
      NATIVE_V2_RECORD(clock_get_reply) time;
      result = native_v2_call(NATIVE_V2_CONST(SYS_CLOCK_GET), &clock, sizeof(clock), &time, sizeof(time));
      if (result) return result;
      deadline = (uint64_t)time.seconds * UINT64_C(1000000000) + time.nanoseconds + UINT64_C(60000000);
    }
  }
}

static int configure(struct desktop *ui)
{
  int result = load_choice(&ui->choice);
  if (result || ui->choice != LATER) return result;
  ui->panel = AUTOSTART_PROMPT;
  const char confirm[] = "Enter\n";
  for (int i = 0; !result && i < CHOICE_COUNT; ++i) {
    result = write_bytes(ui->console, choices[i], text_length(choices[i]));
    if (!result) result = write_bytes(ui->console, "\n", 1);
  }
  if (!result) result = write_bytes(ui->console, confirm, sizeof(confirm) - 1);
  while (!result) {
    result = repaint(ui, dialog_damage);
    int key;
    if (!result) result = next_key(ui->console, &key);
    if (result || key == '\033') break;
    if (key == '\r' || key == '\n') { result = save_choice(ui->choice); break; }
    if (key >= '1' && key <= '3') ui->choice = key - '1';
    else if (key == COMMAND_KEY_UP && ui->choice > LATER) --ui->choice;
    else if (key == COMMAND_KEY_DOWN && ui->choice < NEVER) ++ui->choice;
  }
  ui->panel = HOME;
  return result;
}

static bool route_key(struct desktop *ui, int key)
{
  bool enter = key == '\r' || key == '\n';
  if (key == '\033' || key == '\b') {
    if (ui->panel == HOME) return true;
    back(ui);
  } else if (ui->panel == MESSAGE) {
    if (enter) back(ui);
  } else if (ui->panel == HOME) {
    if (key == COMMAND_KEY_LEFT) ui->focus = (enum shortcut)(ui->focus & ~1);
    if (key == COMMAND_KEY_RIGHT) ui->focus = (enum shortcut)(ui->focus | 1);
    if (key == COMMAND_KEY_UP && ui->focus >= 2) ui->focus -= 2;
    if (key == COMMAND_KEY_DOWN && ui->focus + 2 < SHORTCUT_COUNT) ui->focus += 2;
    if (key == '\t') ui->focus = (ui->focus + 1) % SHORTCUT_COUNT;
    if (enter) return open_shortcut(ui);
  } else if (ui->panel == FILES) {
    if (key == COMMAND_KEY_UP) scroll_files(ui, -1);
    if (key == COMMAND_KEY_DOWN || key == '\t') scroll_files(ui, 1);
    if (key == COMMAND_KEY_LEFT) scroll_files(ui, -FILE_ROWS);
    if (key == COMMAND_KEY_RIGHT) scroll_files(ui, FILE_ROWS);
    if (enter) open_selected(ui);
  }
  return false;
}

int main(void)
{
  static struct desktop ui;
  NATIVE_V2_RECORD(open_reply) display, console;
  NATIVE_V2_RECORD(display_info_reply) info;
  int result = open_display(&display, &info);
  if (result) return result;
  if (info.width != WIDTH || info.height != HEIGHT)
    return close_handle(display.handle, ERR(NOT_SUPPORTED));
  result = open_console(NATIVE_V2_CONST(CONSOLE_READ) | NATIVE_V2_CONST(CONSOLE_WRITE), &console);
  if (result) return close_handle(display.handle, result);
  ui.display = display.handle;
  ui.console = console.handle;
  result = repaint(&ui, screen_area);
  if (!result) result = configure(&ui);
  if (!result) result = repaint(&ui, screen_area);
  const char ready[] = "DESKTOP.ELF READY\n";
  if (!result) result = write_bytes(ui.console, ready, sizeof(ready) - 1);
  while (!result) {
    int key;
    result = next_key(ui.console, &key);
    if (result || route_key(&ui, key)) break;
    result = repaint(&ui, screen_area);
  }
  result = close_handle(ui.console, result);
  return close_handle(ui.display, result);
}
