/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef ELF_DOS_APP_NATIVE_V2_IO_H
#define ELF_DOS_APP_NATIVE_V2_IO_H

/* Select the target SDK. Both wire schemas generate the records used here. */
#ifdef BSD32_V2
#include <bsd/native32_v2.h>
#define NATIVE_V2_RECORD(name) struct bsd32_v2_##name
#define NATIVE_V2_CONST(name) BSD32_V2_##name
#define NATIVE_V2_HEADER(name) BSD32_V2_HEADER(NATIVE_V2_RECORD(name))
#define native_v2_call bsd32_v2_call
#else
#include <bsd/native64_v2.h>
#define NATIVE_V2_RECORD(name) struct bsd64_v2_##name
#define NATIVE_V2_CONST(name) BSD64_V2_##name
#define NATIVE_V2_HEADER(name) BSD64_V2_HEADER(name)
#define native_v2_call bsd64_v2_call
#endif

#define ERR(name) (-(int32_t)NATIVE_V2_CONST(ERROR_##name))

static inline int close_handle(uint64_t handle, int result)
{
  const NATIVE_V2_RECORD(close_request) request = {NATIVE_V2_HEADER(close_request), handle};
  int closed = native_v2_call(NATIVE_V2_CONST(SYS_CLOSE), &request, sizeof(request), NULL, 0);
  return result ? result : closed;
}

static inline int open_file(const char *path, size_t length, uint32_t access,
                            NATIVE_V2_RECORD(open_reply) *file)
{
  const NATIVE_V2_RECORD(open_request) request = {
    .header = NATIVE_V2_HEADER(open_request), .path = (uintptr_t)path,
    .path_bytes = length, .open_flags = access,
  };
  return native_v2_call(NATIVE_V2_CONST(SYS_OPEN), &request, sizeof(request), file, sizeof(*file));
}

static inline int open_console(uint32_t access, NATIVE_V2_RECORD(open_reply) *console)
{
  const NATIVE_V2_RECORD(console_open_request) request = {
    .header = NATIVE_V2_HEADER(console_open_request), .index = NATIVE_V2_CONST(CONSOLE_INDEX),
    .generation = NATIVE_V2_CONST(CONSOLE_GENERATION), .open_flags = access,
  };
  return native_v2_call(NATIVE_V2_CONST(SYS_CONSOLE_OPEN), &request, sizeof(request), console, sizeof(*console));
}

static inline int read_bytes(uint64_t handle, void *bytes, size_t length, NATIVE_V2_RECORD(read_reply) *io)
{
  const NATIVE_V2_RECORD(read_request) request = {
    NATIVE_V2_HEADER(read_request), handle, (uintptr_t)bytes, length,
  };
  return native_v2_call(NATIVE_V2_CONST(SYS_READ), &request, sizeof(request), io, sizeof(*io));
}

static inline int write_bytes(uint64_t handle, const char *bytes, size_t length)
{
  const NATIVE_V2_RECORD(write_request) request = {
    NATIVE_V2_HEADER(write_request), handle, (uintptr_t)bytes, length,
  };
  NATIVE_V2_RECORD(read_reply) io;
  int result = native_v2_call(NATIVE_V2_CONST(SYS_WRITE), &request, sizeof(request), &io, sizeof(io));
  if (result) return result;
  if (io.error) return -(int32_t)io.error;
  return io.transferred == length && !io.io_flags ? 0 : ERR(IO);
}
#endif
