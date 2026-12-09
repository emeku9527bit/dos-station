/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/startup32.h>
#include "../native_v2_directory.h"
#include "../../sdk/common/path/associations.h"
#include "../../sdk/common/path/command_history.h"
#include "../../sdk/common/path/command_line.h"

static const char open_usage[] = "Usage: OPEN [DRIVE:\\]NAME.EXT\n";
static const char run_usage[] = "Usage: RUN [drive:\\]NAME.EXT [ARG ...]\n";
static const char file_usage[] = "Usage: TYPE or DEL NAME.EXT\n";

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

static const char *disk_error(int status)
{
    switch (status) {
    case ERR(NO_DEVICE): return "Disk unavailable\n";
    case ERR(NOENT): return "File not found\n";
    case ERR(READ_ONLY): return "Disk is read-only\n";
    case ERR(INVALID): return "Invalid FAT16 name\n";
    case ERR(UNCERTAIN): return "Disk publication uncertain\n";
    default: return "Disk error\n";
    }
}

static int write_text(uint64_t console, const char *text)
{
    return write_bytes(console, text, text_length(text));
}

static int message_result(uint64_t console, bool interactive, const char *message, int status)
{
    int output = write_text(console, message);
    return output ? output : (interactive ? 0 : status);
}

static int usage(uint64_t console)
{
    return write_text(console,
                      "HELP  DIR  TYPE NAME.EXT  DEL NAME.EXT  EXIT\n"
                      "RUN NAME.EXT [ARG ...]  WRITE NAME.EXT TEXT\n"
                      "OPEN [DRIVE:\\]NAME.EXT\n");
}

static int run_image(const char *path, size_t length, const char *const *args, size_t count,
                     int32_t *exit_status)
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
    if (!status) *exit_status = result.status;
    return close_handle(child.handle, status);
}

static int open_document(const char *argument, int32_t *exit_status, const char **message)
{
    char document[BSD_DOS_PATH_CAPACITY];
    if (bsd_dos_path(argument, document) <= 3) {
        *message = open_usage;
        return ERR(INVALID);
    }
    const char *extension = association_extension(document);
    if (!extension) {
        *message = "No file association\n";
        return ERR(NOENT);
    }

    const char config_path[] = "B:\\" BSD_ASSOCIATIONS_FILENAME;
    struct bsd32_v2_open_reply config;
    int status = open_file(config_path, sizeof(config_path) - 1, BSD32_V2_OPEN_READ, &config);
    if (status) {
        *message = disk_error(status);
        return status;
    }
    char bytes[ASSOCIATION_MAX_BYTES + 1];
    struct bsd32_v2_read_reply io;
    status = read_bytes(config.handle, bytes, sizeof(bytes), &io);
    if (!status && io.error) status = -(int32_t)io.error;
    status = close_handle(config.handle, status);
    if (status) {
        *message = disk_error(status);
        return status;
    }
    if (io.io_flags && io.io_flags != BSD32_V2_IO_EOF) {
        *message = disk_error(ERR(IO));
        return ERR(IO);
    }
    char executable[BSD_DOS_PATH_CAPACITY] = "B:\\";
    int found = io.transferred >= sizeof(bytes) ? ASSOCIATION_INVALID :
                find_association(bytes, (size_t)io.transferred, extension, executable + 3);
    if (found == ASSOCIATION_INVALID) {
        *message = "Invalid associations.ini\n";
        return ERR(INVALID);
    }
    if (found == ASSOCIATION_MISSING) {
        *message = "No file association\n";
        return ERR(NOENT);
    }
    const char *const paths[] = {document};
    return run_image(executable, text_length(executable), paths, 1, exit_status);
}

static int run_executable(const char *const *args, size_t count, int32_t *exit_status,
                          const char **message)
{
    char path[BSD_DOS_PATH_CAPACITY];
    size_t length = bsd_dos_path(args[0], path);
    if (length <= 3) {
        *message = disk_error(ERR(INVALID));
        return ERR(INVALID);
    }
    const char *extension = association_extension(path);
    if (!extension || !verb(extension, "ELF")) {
        *message = "RUN load error=-22\n";
        return ERR(INVALID);
    }
    return run_image(path, length, args + 1, count - 1, exit_status);
}

static int report_status(uint64_t console, const char *prefix, int32_t status)
{
    char output[sizeof("-2147483648\n") - 1];
    size_t pos = sizeof(output);
    uint32_t value = status < 0 ? 0u - (uint32_t)status : (uint32_t)status;
    output[--pos] = '\n';
    do {
        output[--pos] = '0' + value % 10;
        value /= 10;
    } while (value);
    if (status < 0) output[--pos] = '-';
    int error = write_text(console, prefix);
    return error ? error : write_bytes(console, output + pos, sizeof(output) - pos);
}

static int launch_command(uint64_t console, bool interactive, bool open, const char *const *args,
                          size_t count)
{
    const char *message = NULL;
    int32_t exit_status = 0;
    int status = open ? open_document(args[0], &exit_status, &message) :
                        run_executable(args, count, &exit_status, &message);
    if (!interactive) return status ? status : exit_status;
    if (message) return write_text(console, message);
    if (!status) return report_status(console, "RUN status=", exit_status);
    switch (status) {
    case ERR(NOENT): return write_text(console, "RUN load error=-2\n");
    case ERR(BAD_FORMAT): return write_text(console, "RUN load error=-22\n");
    case ERR(POLICY): return write_text(console, "Elftrust rejected the executable or a library\n");
    case ERR(INVALID): case ERR(LIMIT): case ERR(RANGE):
        if (!open && count > 1) return write_text(console, "Invalid RUN arguments\n");
        break;
    }
    return write_text(console, disk_error(status));
}

static int type_file(uint64_t console, const char *path, size_t length)
{
    struct bsd32_v2_open_reply file;
    int status = open_file(path, length, BSD32_V2_OPEN_READ, &file);
    if (status) return status;
    do {
        char bytes[256];
        struct bsd32_v2_read_reply io;
        status = read_bytes(file.handle, bytes, sizeof(bytes), &io);
        if (status) break;
        if (io.error) {
            status = -(int32_t)io.error;
            break;
        }
        if (!io.transferred && io.io_flags == BSD32_V2_IO_EOF) break;
        if (!io.transferred || io.transferred > sizeof(bytes) || io.io_flags) {
            status = ERR(IO);
            break;
        }
        status = write_bytes(console, bytes, (size_t)io.transferred);
    } while (!status);
    status = close_handle(file.handle, status);
    return status ? status : write_text(console, "\n");
}

static int file_command(uint64_t console, bool interactive, const char *name, const char *argument,
                        const char *text, size_t text_bytes)
{
    char path[BSD_DOS_PATH_CAPACITY];
    size_t length = bsd_dos_path(argument, path);
    if (length <= 3) return message_result(console, interactive, disk_error(ERR(INVALID)), ERR(INVALID));
    if (path[0] != 'B') return message_result(console, interactive, disk_error(ERR(NO_DEVICE)), ERR(NO_DEVICE));
    int status;
    const char *success = NULL;
    if (verb(name, "TYPE")) {
        status = type_file(console, path, length);
    } else if (verb(name, "DEL")) {
        status = bsd32_v2_unlink(path, length);
        success = "Deleted\n";
    } else {
        status = bsd32_v2_file_replace(path, length, text, text_bytes);
        success = "Written\n";
    }
    if (status) return message_result(console, interactive, disk_error(status), status);
    return success ? write_text(console, success) : 0;
}

static int execute_command(uint64_t console, size_t count, const char *const *args, const char *tail,
                           size_t tail_bytes, bool *exiting)
{
    const char *name = args[0];
    bool interactive = exiting != NULL;
    bool extra = count > 2 || tail_bytes;
    if (verb(name, "RUN")) {
        if (count == 1 || !*args[1])
            return message_result(console, interactive, run_usage, ERR(INVALID));
        return launch_command(console, interactive, false, args + 1, count - 1);
    }
    if (verb(name, "OPEN")) {
        if (count == 1 || extra)
            return message_result(console, interactive, open_usage, ERR(INVALID));
        return launch_command(console, interactive, true, args + 1, 1);
    }
    if (verb(name, "WRITE")) {
        if (count < 2 || !*args[1] || !tail_bytes)
            return message_result(console, interactive, "Usage: WRITE NAME.EXT TEXT\n", ERR(INVALID));
        return file_command(console, interactive, name, args[1], tail, tail_bytes);
    }
    if (verb(name, "TYPE") || verb(name, "DEL")) {
        if (count == 1 || !*args[1] || extra)
            return message_result(console, interactive, file_usage, ERR(INVALID));
        return file_command(console, interactive, name, args[1], NULL, 0);
    }
    if (count != 1 || extra)
        return message_result(console, interactive, "Unexpected argument\n", ERR(INVALID));
    if (verb(name, "DIR")) {
        int status = list_root(console, "B:\\", 3);
        return status ? message_result(console, interactive, disk_error(status), status) : 0;
    }
    if (verb(name, "HELP")) return usage(console);
    if (verb(name, "EXIT")) {
        if (interactive) *exiting = true;
        return write_text(console, "COMMAND.ELF EXIT OK\n");
    }
    return message_result(console, interactive, "Unknown command\n", ERR(INVALID));
}

static int execute_line(uint64_t console, struct bsd_command_line *line, bool *exiting)
{
    struct bsd_command_cursor cursor = {line->bytes, line->bytes, line->bytes + line->length};
    struct bsd_command_token word;
    enum bsd_token_result token = bsd_command_next(&cursor, &word);
    if (token == BSD_TOKEN_END) return 0;
    if (token == BSD_TOKEN_INVALID) return write_text(console, "Invalid command syntax\n");

    const char *args[BSD32_ARG_MAX + 1] = {word.text};
    size_t count = 1;
    token = bsd_command_next(&cursor, &word);
    if (token == BSD_TOKEN_INVALID) return write_text(console, "Invalid path argument\n");
    if (token == BSD_TOKEN_OK) args[count++] = word.text;

    const char *tail = cursor.read, *end = cursor.end;
    while (tail < end && bsd_command_space(*tail)) ++tail;
    while (end > tail && bsd_command_space(end[-1])) --end;
    if (!verb(args[0], "RUN"))
        return execute_command(console, count, args, tail, (size_t)(end - tail), exiting);

    while ((token = bsd_command_next(&cursor, &word)) != BSD_TOKEN_END) {
        if (token == BSD_TOKEN_INVALID || count == sizeof(args) / sizeof(args[0]))
            return write_text(console, "Invalid RUN arguments\n");
        args[count++] = word.text;
    }
    return execute_command(console, count, args, NULL, 0, exiting);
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
    static struct command_history history;
    enum command_escape escape = COMMAND_TEXT;
    unsigned history_distance = 0;
    bool exiting = false, overflow = false;
    int status = write_text(console, "COMMAND.ELF READY\nCMD> ");
    while (!status && !exiting) {
        unsigned char key;
        int input = read_key(console, &key);
        if (input == ERR(IO) || (!input && key >= 128)) {
            line.discard = true;
            line.after_cr = false;
            escape = COMMAND_TEXT;
            continue;
        }
        if (input) return input;
        int decoded = command_input_key(&escape, key);
        if (!decoded) continue;
        if (decoded == COMMAND_KEY_UP) {
            if (line.discard && !overflow) continue;
            const char *previous = command_history_previous(&history, &history_distance);
            if (previous) {
                while (line.length && !status) {
                    --line.length;
                    status = write_text(console, "\b \b");
                }
                if (status) break;
                line.length = text_length(previous);
                char echo[COMMAND_LINE_BYTES];
                for (size_t i = 0; i < line.length; ++i) {
                    line.bytes[i] = previous[i];
                    echo[i] = previous[i] == '\t' ? ' ' : previous[i];
                }
                line.discard = line.after_cr = overflow = false;
                status = write_bytes(console, echo, line.length);
            }
            continue;
        }
        if (line.length == COMMAND_LINE_BYTES && !line.discard &&
            (key == '\t' || (key >= ' ' && key < 127))) {
            overflow = true;
            line.discard = true;
        }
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
            command_history_add(&history, line.bytes, line.length);
            status = write_text(console, "\n");
            if (!status) status = execute_line(console, &line, &exiting);
            break;
        case BSD_LINE_DROPPED:
            status = write_text(console, overflow ? "\nLine too long\n" : "\nInput discarded\n");
            break;
        }
        bsd_line_reset(&line);
        history_distance = 0;
        overflow = false;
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
    int status = open_console(BSD32_V2_CONSOLE_WRITE, &console);
    if (status) return status;

    const char *text = NULL;
    size_t length = 0, count = (size_t)argc - 1;
    char words[COMMAND_LINE_BYTES];
    if (count > 2 && verb(args[0], "WRITE")) {
        for (size_t i = 2; i < count; ++i) {
            size_t size = text_length(args[i]);
            size_t separator = i != 2;
            if (size + separator > sizeof(words) - length)
                return close_handle(console.handle, ERR(LIMIT));
            if (separator) words[length++] = ' ';
            for (size_t j = 0; j < size; ++j) words[length++] = args[i][j];
        }
        text = words;
        count = 2;
    }
    status = execute_command(console.handle, count, args, text, length, NULL);
    return close_handle(console.handle, status);
}
