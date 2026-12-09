/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef ELF_DOS_APP_NATIVE_V2_DISPLAY_H
#define ELF_DOS_APP_NATIVE_V2_DISPLAY_H
#include "native_v2_io.h"

enum { DISPLAY_TILE_PIXELS = NATIVE_V2_CONST(DISPLAY_MAX_PRESENT_BYTES) / sizeof(uint32_t) };

static inline int open_display(NATIVE_V2_RECORD(open_reply) *handle,
                               NATIVE_V2_RECORD(display_info_reply) *display, uint32_t flags)
{
  NATIVE_V2_RECORD(display_list_reply) list;
  int result = native_v2_call(NATIVE_V2_CONST(SYS_DISPLAY_LIST), NULL, 0, &list, sizeof(list));
  if (result) return result;
  if (!list.count) return ERR(NO_DEVICE);
  const NATIVE_V2_RECORD(display_open_request) open = {
    .header = NATIVE_V2_HEADER(display_open_request), .index = list.index, .generation = list.generation, .open_flags = flags,
  };
  result = native_v2_call(NATIVE_V2_CONST(SYS_DISPLAY_OPEN), &open, sizeof(open), handle, sizeof(*handle));
  if (result) return result;
  const NATIVE_V2_RECORD(display_info_request) request = {
    NATIVE_V2_HEADER(display_info_request), handle->handle,
  };
  result = native_v2_call(NATIVE_V2_CONST(SYS_DISPLAY_INFO), &request, sizeof(request), display, sizeof(*display));
  if (!result && (display->format != NATIVE_V2_CONST(DISPLAY_FORMAT_XRGB8888) ||
                  !display->width || !display->height || display->pitch < (uint64_t)display->width * 4))
    result = ERR(NOT_SUPPORTED);
  return result ? close_handle(handle->handle, result) : 0;
}

static inline int present_tile(uint64_t handle, const uint32_t *pixels,
                               uint32_t x, uint32_t y, uint32_t width, uint32_t height)
{
  const NATIVE_V2_RECORD(display_present_request) request = {
    .header = NATIVE_V2_HEADER(display_present_request), .handle = handle,
    .buffer = (uintptr_t)pixels, .length = width * height * sizeof(*pixels),
    .x = x, .y = y, .width = width, .height = height, .source_pitch = width * sizeof(*pixels),
  };
  return native_v2_call(NATIVE_V2_CONST(SYS_DISPLAY_PRESENT), &request, sizeof(request), NULL, 0);
}
#endif
