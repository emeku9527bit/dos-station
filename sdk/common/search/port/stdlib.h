/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_PICOLIBC_SEARCH_PORT_STDLIB_H
#define BSD_PICOLIBC_SEARCH_PORT_STDLIB_H

#include <stddef.h>

/* Build the unmodified upstream definition under the SDK's private name. */
#define STRINGIFY_INNER(value) #value
#define STRINGIFY(value) STRINGIFY_INNER(value)
void *bsearch(const void *key, const void *base, size_t count, size_t size,
              int (*compare)(const void *, const void *))
    __asm__(STRINGIFY(__USER_LABEL_PREFIX__) "pico_bsearch_impl")
    __attribute__((visibility("hidden")));
#undef STRINGIFY
#undef STRINGIFY_INNER

#endif
