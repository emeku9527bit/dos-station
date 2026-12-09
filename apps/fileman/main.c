/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/dos_path.h>
#include "../native_v2_io.h"

static int list(uint64_t console, const char *root, size_t length)
{
  const NATIVE_V2_RECORD(dir_open_request) open = {
    .header = NATIVE_V2_HEADER(dir_open_request), .path = (uintptr_t)root, .path_bytes = length,
  };
  NATIVE_V2_RECORD(open_reply) directory;
  int result = native_v2_call(NATIVE_V2_CONST(SYS_DIR_OPEN), &open, sizeof(open), &directory, sizeof(directory));
  if (result) return result;
  NATIVE_V2_RECORD(dir_entry) entries[8];
  const NATIVE_V2_RECORD(dir_next_request) next = {
    .header = NATIVE_V2_HEADER(dir_next_request), .handle = directory.handle,
    .records = (uintptr_t)entries, .capacity = sizeof(entries) / sizeof(*entries),
    .stride = sizeof(*entries), .record_version = NATIVE_V2_CONST(WIRE_VERSION),
  };
  while (!result) {
    NATIVE_V2_RECORD(dir_next_reply) reply;
    result = native_v2_call(NATIVE_V2_CONST(SYS_DIR_NEXT), &next, sizeof(next), &reply, sizeof(reply));
    if (result) break;
    if (reply.count > next.capacity || (!reply.count && !reply.end)) {
      result = ERR(IO);
      break;
    }
    for (size_t i = 0; !result && i < reply.count; ++i) {
      size_t size = entries[i].name_bytes;
      if (!size || size >= sizeof(entries[i].name)) {
        result = ERR(IO);
        break;
      }
      entries[i].name[size++] = '\n';
      result = write_bytes(console, (const char *)entries[i].name, size);
    }
    if (reply.end) break;
  }
  return close_handle(directory.handle, result);
}

static int preview(uint64_t console, const char *path, size_t length)
{
  NATIVE_V2_RECORD(open_reply) file;
  int result = open_file(path, length, NATIVE_V2_CONST(OPEN_READ), &file);
  if (result) return result;
  size_t remaining = 4096;
  char text[256];
  while (!result && remaining) {
    NATIVE_V2_RECORD(read_reply) io;
    size_t want = remaining < sizeof(text) ? remaining : sizeof(text);
    result = read_bytes(file.handle, text, want, &io);
    if (result) break;
    if (io.error) {
      result = -(int32_t)io.error;
      break;
    }
    if (!io.transferred && io.io_flags == NATIVE_V2_CONST(IO_EOF)) break;
    if (!io.transferred || io.transferred > want || io.io_flags) {
      result = ERR(IO);
      break;
    }
    for (size_t i = 0; i < io.transferred; ++i) {
      unsigned char byte = (unsigned char)text[i];
      if ((byte < ' ' && byte != '\r' && byte != '\n' && byte != '\t') || byte > '~') text[i] = '.';
    }
    result = write_bytes(console, text, (size_t)io.transferred);
    remaining -= io.transferred;
  }
  if (!result) result = write_bytes(console, "\n", 1);
  return close_handle(file.handle, result);
}

int main(int argc, char **argv)
{
  char path[BSD_DOS_PATH_CAPACITY];
  size_t length = argc <= 2 ? bsd_dos_path(argc == 2 ? argv[1] : "B:\\", path) : 0;
  if (!length) return ERR(INVALID);
  NATIVE_V2_RECORD(open_reply) console;
  int result = open_console(NATIVE_V2_CONST(CONSOLE_WRITE), &console);
  if (result) return result;
  result = length == 3 ? list(console.handle, path, length) : preview(console.handle, path, length);
  return close_handle(console.handle, result);
}
