/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/native32_v2.h>
#include <bsd/errno.h>
#include "platform.h"
#include "arena.h"

static unsigned char *heap;
static size_t used;

void video_decoder_heap(void *memory)
{
  heap = memory;
  used = 0;
}

void *bsd_heap_more(ptrdiff_t increment)
{
  /* Begin just before the allocator's max-aligned first payload. */
  const size_t head = _Alignof(max_align_t) - sizeof(size_t);
  if (!heap || increment < 0 || (size_t)increment > AV1_HEAP_BYTES - head - used) {
    errno = ENOMEM;
    return (void *)-1;
  }
  void *previous = heap + head + used;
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
