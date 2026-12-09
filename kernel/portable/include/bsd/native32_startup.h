/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_NATIVE32_STARTUP_H
#define BSD_NATIVE32_STARTUP_H
#include <stddef.h>
#include <stdint.h>
#include <bsd/startup32.h>

#define K32_STARTUP_CORRUPT 1

struct k32_arg {
    const unsigned char *bytes;
    size_t length;
};

/* Resolver supplies writable supervisor aliases; positive results mean that
 * a kernel ownership/mapping invariant is broken. */
typedef int (*k32_stack_page)(const void *context, uint32_t va, unsigned char **alias);
int k32_startup_prepare(uint32_t bottom, uint32_t top, size_t argc,
                        const struct k32_arg *args, k32_stack_page page,
                        const void *context, uint32_t *esp);
#endif
