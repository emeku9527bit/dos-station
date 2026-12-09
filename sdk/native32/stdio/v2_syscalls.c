/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/native32_v2.h>
#include "v2_backend.h"

int32_t bsd_stdio_v2_call(uint32_t id, const void *request, uint32_t request_bytes,
                          void *reply, uint32_t reply_bytes)
{
    return bsd32_v2_call(id, request, request_bytes, reply, reply_bytes);
}
