/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef ELF_DOS_APP_NATIVE_V2_DIRECTORY_H
#define ELF_DOS_APP_NATIVE_V2_DIRECTORY_H

#include "native_v2_io.h"

static inline int list_root(uint64_t console, const char *root, size_t length)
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

#endif
