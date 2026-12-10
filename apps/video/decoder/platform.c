/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/native32_v2.h>
#include <bsd/errno.h>
#include "platform.h"
#include "arena.h"

_Alignas(max_align_t) unsigned char video_workspace[AV1_HEAP_BYTES];
static size_t used;

void *bsd_heap_more(ptrdiff_t increment)
{
  /* Begin just before the allocator's max-aligned first payload. */
  const size_t head = _Alignof(max_align_t) - sizeof(size_t);
  if (increment < 0 || (size_t)increment > sizeof(video_workspace) - head - used) {
    errno = ENOMEM;
    return (void *)-1;
  }
  void *previous = video_workspace + head + used;
  used += (size_t)increment;
  return previous;
}

int abs(int value)
{
  return value < 0 ? -value : value;
}

long long llabs(long long value)
{
  return value < 0 ? -value : value;
}

_Noreturn void abort(void)
{
  bsd32_v2_exit((uint32_t)(-(int32_t)BSD32_V2_ERROR_BAD_FORMAT));
}
