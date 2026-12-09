/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef ELF_DOS_APP_NATIVE_V2_PROCESS_H
#define ELF_DOS_APP_NATIVE_V2_PROCESS_H

#include <bsd/startup32.h>
#include "native_v2_io.h"

static inline size_t text_length(const char *text)
{
    size_t length = 0;
    while (text[length]) ++length;
    return length;
}

static inline int run_image(const char *path, size_t length, const char *const *args, size_t count,
                     struct bsd32_v2_process_wait_reply *result)
{
    if (count >= BSD32_ARG_MAX) return ERR(LIMIT);
    struct bsd32_v2_spawn_string arguments[BSD32_ARG_MAX] = {
        {NATIVE_V2_HEADER(spawn_string), (uintptr_t)path, length},
    };
    for (size_t i = 0; i < count; ++i)
        arguments[i + 1] = (struct bsd32_v2_spawn_string){
            NATIVE_V2_HEADER(spawn_string), (uintptr_t)args[i], text_length(args[i]),
        };

    struct bsd32_v2_open_reply image;
    int status = open_file(path, length, BSD32_V2_OPEN_READ, &image);
    if (status) return status;
    const struct bsd32_v2_spawn_request request = {
        .header = NATIVE_V2_HEADER(spawn_request), .image = image.handle,
        .format = BSD32_V2_FORMAT_ELF, .abi_profile = BSD32_V2_MAJOR,
        .argv = (uintptr_t)arguments, .argc = count + 1,
    };
    struct bsd32_v2_spawn_reply child;
    status = bsd32_v2_call(BSD32_V2_SYS_PROCESS_SPAWN, &request, sizeof(request), &child, sizeof(child));
    if (status) return close_handle(image.handle, status);
    status = close_handle(image.handle, 0);
    if (status) return close_handle(child.handle, status);

    const struct bsd32_v2_join_request wait = {
        NATIVE_V2_HEADER(join_request), child.handle, UINT64_MAX,
    };
    status = bsd32_v2_call(BSD32_V2_SYS_PROCESS_WAIT, &wait, sizeof(wait), result, sizeof(*result));
    return close_handle(child.handle, status);
}

#endif
