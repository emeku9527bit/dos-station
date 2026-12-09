/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_NATIVE32_H
#define BSD_NATIVE32_H
#include <stdint.h>
#include <bsd/abi32.h>

static inline int32_t bsd32_call(uint32_t number, uint32_t a, uint32_t b, uint32_t c)
{
    __asm__ volatile("int %1" : "+a"(number)
                     : "i"(BSD32_GATE), "b"(a), "c"(b), "d"(c) : "memory", "cc");
    return (int32_t)number;
}

static inline int32_t bsd32_abi_version(void *out_version)
{
    return bsd32_call(BSD32_SYS_ABI_VERSION, (uintptr_t)out_version, 0, 0);
}

static inline int32_t bsd32_write(uint32_t handle, const void *buffer, uint32_t length)
{
    return bsd32_call(BSD32_SYS_WRITE, handle, (uintptr_t)buffer, length);
}

_Noreturn void bsd32_process_exit(int32_t status);
#endif
