/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/native32_v2.h>
#include "vm_backend.h"

_Static_assert(BSD_HEAP_VM_MAX_BLOCKS == BSD32_V2_MAX_MEM_BLOCKS &&
               BSD_HEAP_VM_MAX_BYTES == BSD32_V2_MAX_MEM_BYTES,
               "allocator growth fits the Native32 v2 budget");

bool bsd_heap_vm_allocate(size_t bytes, uintptr_t *base, size_t *actual_size)
{
    struct bsd32_v2_mem_alloc_reply reply;
    if (bsd32_v2_mem_alloc(bytes, &reply))
        return false;
    if (reply.address > UINTPTR_MAX || reply.actual_size > SIZE_MAX)
        bsd32_v2_exit((uint32_t)-(int32_t)BSD32_V2_ERROR_BAD_ADDRESS);

    *base = (uintptr_t)reply.address;
    *actual_size = (size_t)reply.actual_size;
    return true;
}

void bsd_heap_vm_release(uintptr_t base)
{
    int32_t error = bsd32_v2_mem_free(base);
    if (error)
        bsd32_v2_exit((uint32_t)error);
}
