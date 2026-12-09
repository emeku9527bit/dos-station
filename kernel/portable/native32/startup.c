/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/native32_startup.h>
#include <bsd/kernel.h>

#define TABLE_MAX (BSD32_ARGV_OFFSET + 4u * (BSD32_ARG_MAX + 1u))

static void put_word(unsigned char *bytes, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        bytes[i] = (unsigned char)(value >> (8 * i));
}

int k32_startup_prepare(uint32_t bottom, uint32_t top, size_t argc,
                        const struct k32_arg *args, k32_stack_page page,
                        const void *context, uint32_t *esp)
{
    if (!page || !esp) return K_EINVAL;
    if (argc > BSD32_ARG_MAX) return K_ERANGE;
    if (argc && !args) return K_EINVAL;
    size_t size = 0;
    for (size_t i = 0; i < argc; ++i) {
        if (size >= BSD32_ARG_BYTES_MAX ||
            args[i].length > BSD32_ARG_BYTES_MAX - size - 1) return K_ERANGE;
        if (args[i].length && !args[i].bytes) return K_EINVAL;
        for (size_t j = 0; j < args[i].length; ++j)
            if (!args[i].bytes[j]) return K_EINVAL;
        size += args[i].length + 1;
    }

    size_t header = BSD32_ARGV_OFFSET + 4 * (argc + 1);
    if (bottom > top || (bottom % K_PAGE_SIZE) || (top % K_PAGE_SIZE))
        return K_EINVAL;
    if (size + header > top - bottom) return K_ENOMEM;
    uint32_t strings = top - size;
    uint32_t start = (strings - header) & ~(uint32_t)(BSD32_STARTUP_ALIGNMENT - 1);
    if (start < bottom) return K_ENOMEM;

    /* The stack top is page aligned. The largest block needs two pages. */
    _Static_assert(BSD32_ARG_BYTES_MAX + TABLE_MAX + BSD32_STARTUP_ALIGNMENT - 1 <=
                   2 * K_PAGE_SIZE, "startup spans at most two pages");
    unsigned char *pages[2];
    uint32_t first = start & ~(uint32_t)(K_PAGE_SIZE - 1);
    for (uint32_t va = first; va < top; va += K_PAGE_SIZE) {
        unsigned char **alias = &pages[(va - first) / K_PAGE_SIZE];
        *alias = NULL;
        int error = page(context, va, alias);
        if (error) return error;
        if (!*alias) return K32_STARTUP_CORRUPT;
    }

    unsigned char table[TABLE_MAX] = {0};
    put_word(table + BSD32_ARGC_OFFSET, argc);
    uint32_t string = strings;
    for (size_t i = 0; i < argc; ++i) {
        put_word(table + BSD32_ARGV_OFFSET + 4 * i, string);
        string += args[i].length + 1;
    }

    /* A table or string can straddle pages. Walk virtual bytes through the
     * resolved aliases without dereferencing user VAs or joining PAs. */
    for (size_t i = 0, va = start; va < strings; ++i, ++va)
        pages[(va - first) / K_PAGE_SIZE][va % K_PAGE_SIZE] = i < header ? table[i] : 0;
    for (size_t i = 0, va = strings; i < argc; ++i) {
        for (size_t j = 0; j < args[i].length; ++j, ++va)
            pages[(va - first) / K_PAGE_SIZE][va % K_PAGE_SIZE] = args[i].bytes[j];
        pages[(va - first) / K_PAGE_SIZE][va % K_PAGE_SIZE] = 0;
        ++va;
    }
    *esp = start;
    return K_OK;
}
