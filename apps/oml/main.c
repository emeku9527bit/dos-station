/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/dos_path.h>
#include "../native_v2_io.h"

static size_t length(const char *text)
{
    size_t bytes = 0;
    while (text[bytes]) ++bytes;
    return bytes;
}

static int report(const char *message, int status)
{
    NATIVE_V2_RECORD(open_reply) console;
    if (!open_console(NATIVE_V2_CONST(CONSOLE_WRITE), &console))
        (void)close_handle(console.handle, write_bytes(console.handle, message, length(message)));
    return status;
}

int main(int argc, char **argv)
{
    char path[BSD_DOS_PATH_CAPACITY];
    size_t path_bytes = argc > 1 ? bsd_dos_path(argv[1], path) : 0;
    if (path_bytes <= 3 || path[0] != 'B')
        return report("Usage: RUN B:\\OML.ELF B:\\GAME.EXE [arguments]\n", ERR(INVALID));

    char tail[126];
    size_t used = 0;
    for (int i = 2; i < argc; ++i) {
        size_t bytes = length(argv[i]);
        if (bytes >= sizeof(tail) - used)
            return report("OML: DOS command tail exceeds 126 bytes\n", ERR(LIMIT));
        tail[used++] = ' ';
        for (size_t j = 0; j < bytes; ++j) tail[used++] = argv[i][j];
    }
    const NATIVE_V2_RECORD(spawn_string) args[] = {
        {NATIVE_V2_HEADER(spawn_string), (uintptr_t)path, path_bytes},
        {NATIVE_V2_HEADER(spawn_string), (uintptr_t)tail, used},
    };
    NATIVE_V2_RECORD(open_reply) file;
    int status = open_file(path, path_bytes, NATIVE_V2_CONST(OPEN_READ), &file);
    if (status) return report("OML: cannot open DOS executable\n", status);
    const NATIVE_V2_RECORD(spawn_request) spawn = {
        .header = NATIVE_V2_HEADER(spawn_request), .image = file.handle,
        .format = NATIVE_V2_CONST(FORMAT_DOS_MZ), .argv = (uintptr_t)args, .argc = used ? 2 : 1,
    };
    NATIVE_V2_RECORD(spawn_reply) child;
    status = native_v2_call(NATIVE_V2_CONST(SYS_PROCESS_SPAWN), &spawn, sizeof(spawn), &child, sizeof(child));
    int closed = close_handle(file.handle, 0);
    if (status == ERR(BAD_FORMAT)) return report("OML: unsupported or malformed DOS executable\n", status);
    if (status) return report("OML: DOS process setup failed\n", status);
    if (closed) return close_handle(child.handle, closed);

    const NATIVE_V2_RECORD(join_request) wait = {NATIVE_V2_HEADER(join_request), child.handle, UINT64_MAX};
    NATIVE_V2_RECORD(process_wait_reply) result;
    status = native_v2_call(NATIVE_V2_CONST(SYS_PROCESS_WAIT), &wait, sizeof(wait), &result, sizeof(result));
    status = close_handle(child.handle, status);
    if (status) return report("OML: DOS process wait failed\n", status);
    if (result.kind == NATIVE_V2_CONST(EXIT_TIMEOUT))
        return report("OML: DOS execution time limit reached\n", ERR(TIMEOUT));
    if (result.kind != NATIVE_V2_CONST(EXIT_NORMAL))
        return report("OML: unsupported DOS operation or guest fault\n", result.status);
    return result.status;
}
