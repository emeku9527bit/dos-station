/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/startup32.h>
#include "../native_v2_io.h"
#include "../../sdk/common/path/associations.h"
#include "../../sdk/common/path/command_line.h"

static size_t text_length(const char *text)
{
    size_t length = 0;
    while (text[length]) ++length;
    return length;
}

static int verb(const char *input, const char *expected)
{
    for (; *expected; ++expected)
        if (bsd_dos_upper(*input++) != *expected) return 0;
    return !*input;
}

static int run_image(const char *path, size_t length, const char *const *args, size_t count)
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
    struct bsd32_v2_process_wait_reply result;
    status = bsd32_v2_call(BSD32_V2_SYS_PROCESS_WAIT, &wait, sizeof(wait), &result, sizeof(result));
    return close_handle(child.handle, status ? status : result.status);
}

static int open_document(const char *argument)
{
    char document[BSD_DOS_PATH_CAPACITY];
    if (bsd_dos_path(argument, document) <= 3) return ERR(INVALID);
    const char *extension = association_extension(document);
    if (!extension) return ERR(NOENT);

    const char config_path[] = "B:\\" BSD_ASSOCIATIONS_FILENAME;
    struct bsd32_v2_open_reply config;
    int status = open_file(config_path, sizeof(config_path) - 1, BSD32_V2_OPEN_READ, &config);
    if (status) return status;
    char bytes[ASSOCIATION_MAX_BYTES + 1];
    struct bsd32_v2_read_reply io;
    status = read_bytes(config.handle, bytes, sizeof(bytes), &io);
    if (!status && io.error) status = -(int32_t)io.error;
    status = close_handle(config.handle, status);
    if (status) return status;
    if (io.transferred >= sizeof(bytes) || (io.io_flags && io.io_flags != BSD32_V2_IO_EOF))
        return ERR(INVALID);

    char executable[BSD_DOS_PATH_CAPACITY] = "B:\\";
    int found = find_association(bytes, (size_t)io.transferred, extension, executable + 3);
    if (found != ASSOCIATION_FOUND) return found == ASSOCIATION_MISSING ? ERR(NOENT) : ERR(INVALID);
    const char *const paths[] = {document};
    return run_image(executable, text_length(executable), paths, 1);
}

static int write_text(uint64_t console, const char *text)
{
    return write_bytes(console, text, text_length(text));
}

static int usage(uint64_t console)
{
    const char help[] = "COMMAND.ELF OPEN [DRIVE:\\]NAME.EXT\n"
                        "COMMAND.ELF RUN [DRIVE:\\]NAME.ELF [ARG ...]\n";
    return write_bytes(console, help, sizeof(help) - 1);
}

static int run_executable(const char *argument, const char *const *args, size_t count)
{
    char path[BSD_DOS_PATH_CAPACITY];
    size_t size = bsd_dos_path(argument, path);
    if (size <= 3) return ERR(INVALID);
    const char *extension = association_extension(path);
    if (!extension || !verb(extension, "ELF")) return ERR(INVALID);
    return run_image(path, size, args, count);
}

static bool run_command(size_t count, const char *const *args, int *status)
{
    if (count == 2 && verb(args[0], "OPEN")) {
        *status = open_document(args[1]);
        return true;
    }
    if (count >= 2 && verb(args[0], "RUN")) {
        *status = run_executable(args[1], args + 2, count - 2);
        return true;
    }
    return false;
}

static int report_status(uint64_t console, int32_t status)
{
    char output[sizeof("status=-2147483648\n") - 1];
    const char prefix[] = "status=";
    size_t pos = sizeof(output);
    uint32_t value = status < 0 ? 0u - (uint32_t)status : (uint32_t)status;
    output[--pos] = '\n';
    do {
        output[--pos] = '0' + value % 10;
        value /= 10;
    } while (value);
    if (status < 0) output[--pos] = '-';
    for (size_t i = sizeof(prefix) - 1; i;) output[--pos] = prefix[--i];
    return write_bytes(console, output + pos, sizeof(output) - pos);
}

static int execute_line(uint64_t console, struct bsd_command_line *line, bool *exiting)
{
    struct bsd_command_cursor cursor = {line->bytes, line->bytes, line->bytes + line->length};
    const char *args[BSD32_ARG_MAX + 1];
    size_t count = 0;
    for (;;) {
        struct bsd_command_token word;
        enum bsd_token_result result = bsd_command_next(&cursor, &word);
        if (result == BSD_TOKEN_END) break;
        if (result == BSD_TOKEN_INVALID) return report_status(console, ERR(INVALID));
        if (count == sizeof(args) / sizeof(args[0])) return report_status(console, ERR(LIMIT));
        args[count++] = word.text;
    }
    if (!count) return 0;
    if (count == 1 && verb(args[0], "EXIT")) {
        *exiting = true;
        return 0;
    }
    int status;
    if (count == 1 && verb(args[0], "HELP")) {
        status = usage(console);
        return status ? status : write_text(console, "EXIT\n");
    }
    if (!run_command(count, args, &status)) status = ERR(INVALID);
    return report_status(console, status);
}

static int read_key(uint64_t console, unsigned char *key)
{
    const struct bsd32_v2_wait_item item = {
        NATIVE_V2_HEADER(wait_item), console, BSD32_V2_WAIT_READABLE, 0,
    };
    for (;;) {
        struct bsd32_v2_wait_many_reply ready;
        int status = bsd32_v2_wait_many(&item, 1, UINT64_MAX, &ready);
        if (status) return status;
        struct bsd32_v2_read_reply io;
        status = read_bytes(console, key, 1, &io);
        if (status) return status;
        if (!io.transferred && !io.io_flags && io.error == BSD32_V2_ERROR_AGAIN) continue;
        if (io.error) return -(int32_t)io.error;
        return io.transferred == 1 && !io.io_flags ? 0 : ERR(IO);
    }
}

static int prompt(uint64_t console)
{
    static struct bsd_command_line line;
    bool exiting = false;
    int status = write_text(console, "CMD> ");
    while (!status && !exiting) {
        unsigned char key;
        int input = read_key(console, &key);
        if (input == ERR(IO) || (!input && key >= 128)) {
            line.discard = true;
            line.after_cr = false;
            continue;
        }
        if (input) return input;
        switch (bsd_line_feed(&line, key)) {
        case BSD_LINE_ECHO: {
            char echo = key == '\t' ? ' ' : (char)key;
            status = write_bytes(console, &echo, 1);
            continue;
        }
        case BSD_LINE_ERASE:
            status = write_text(console, "\b \b");
            continue;
        case BSD_LINE_IGNORE:
            continue;
        case BSD_LINE_EOL:
            status = write_text(console, "\n");
            if (!status) status = execute_line(console, &line, &exiting);
            break;
        case BSD_LINE_DROPPED:
            status = write_text(console, "\nInput discarded\n");
            break;
        }
        bsd_line_reset(&line);
        if (!status && !exiting) status = write_text(console, "CMD> ");
    }
    return status;
}

int main(int argc, char **argv)
{
    if (argc < 1 || argc > BSD32_ARG_MAX) return ERR(INVALID);
    struct bsd32_v2_open_reply console;
    if (argc == 1) {
        int status = open_console(BSD32_V2_CONSOLE_READ | BSD32_V2_CONSOLE_WRITE, &console);
        return status ? status : close_handle(console.handle, prompt(console.handle));
    }
    const char *args[BSD32_ARG_MAX - 1];
    for (int i = 1; i < argc; ++i) args[i - 1] = argv[i];
    int status;
    if (run_command((size_t)argc - 1, args, &status)) return status;
    status = open_console(BSD32_V2_CONSOLE_WRITE, &console);
    if (status) return status;
    status = usage(console.handle);
    if (!status && (argc != 2 || !verb(args[0], "HELP"))) status = ERR(INVALID);
    return close_handle(console.handle, status);
}
