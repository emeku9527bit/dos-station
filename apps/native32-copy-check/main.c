/* SPDX-License-Identifier: BSD-2-Clause */
#include <stdbool.h>
#include <bsd/native32_v2.h>
#include "../native32_crc32.h"

#define ERROR(name) (-(int32_t)BSD32_V2_ERROR_##name)
static const char temporary[] = "B:\\COPYCHK.TMP";
static unsigned char buffer[BSD32_V2_MAX_WRITE];
_Static_assert(BSD32_V2_MAX_WRITE <= BSD32_V2_MAX_READ, "copy fits one read");

static char uppercase(char value)
{
    return value >= 'a' && value <= 'z' ? value - ('a' - 'A') : value;
}

static bool equals(const char *input, const char *uppercase_text)
{
    while (*uppercase_text)
        if (uppercase(*input++) != *uppercase_text++) return false;
    return !*input;
}

static uint32_t path_bytes(const char *path)
{
    uint32_t length = 0;
    while (length <= BSD32_V2_MAX_PATH && path[length]) ++length;
    return length;
}

static int absent(const char *path, uint32_t bytes)
{
    struct bsd32_v2_stat_reply stat;
    int error = bsd32_v2_stat(path, bytes, &stat);
    return error == ERROR(NOENT) ? 0 : error ? error : ERROR(EXISTS);
}

static int complete_io(int error, const struct bsd32_v2_read_reply *reply, uint32_t expected)
{
    if (error) return error;
    if (reply->error > 0) return -reply->error;
    return reply->error || reply->io_flags || reply->transferred != expected ? ERROR(IO) : 0;
}

static int read_file(const char *path, uint32_t bytes, uint32_t *length)
{
    struct bsd32_v2_open_reply file;
    int error = bsd32_v2_open(path, bytes, BSD32_V2_OPEN_READ, 0, &file);
    if (error) return error;
    struct bsd32_v2_stat_reply stat;
    error = bsd32_v2_handle_stat(file.handle, &stat);
    if (!error && stat.size > sizeof(buffer)) error = ERROR(RANGE);
    if (!error) {
        *length = (uint32_t)stat.size;
        if (*length) {
            struct bsd32_v2_read_reply reply;
            error = complete_io(bsd32_v2_read(file.handle, buffer, *length, &reply), &reply, *length);
        }
    }
    int closed = bsd32_v2_close(file.handle);
    return error ? error : closed;
}

int bsd32_main(int argc, char **argv)
{
    if (argc != 3 && (argc != 4 || !equals(argv[3], "/VERIFY"))) return ERROR(INVALID);
    const bool verify = argc == 4;
    const char *destination = argv[2];
    const uint32_t dest_bytes = path_bytes(destination);
    if (dest_bytes < 4 || dest_bytes > BSD32_V2_MAX_PATH ||
        uppercase(destination[0]) != 'B' || destination[1] != ':' || destination[2] != '\\' ||
        equals(destination, temporary)) return ERROR(INVALID);

    int error = absent(destination, dest_bytes);
    if (!error) error = absent(temporary, sizeof(temporary) - 1);
    if (error) return error;
    uint32_t length;
    error = read_file(argv[1], path_bytes(argv[1]), &length);
    if (error) return error;
    uint32_t checksum = verify ? crc32(UINT32_MAX, buffer, length) : 0;

    struct bsd32_v2_open_reply file;
    error = bsd32_v2_open(temporary, sizeof(temporary) - 1,
                          BSD32_V2_OPEN_WRITE | BSD32_V2_OPEN_CREATE, 0, &file);
    if (error) return error;
    if (length) {
        struct bsd32_v2_read_reply reply;
        error = complete_io(bsd32_v2_write(file.handle, buffer, length, &reply), &reply, length);
    }
    int closed = bsd32_v2_close(file.handle);
    if (!error) error = closed;
    if (!error && verify) {
        uint32_t readback;
        error = read_file(temporary, sizeof(temporary) - 1, &readback);
        if (!error && (readback != length || crc32(UINT32_MAX, buffer, readback) != checksum))
            error = ERROR(IO);
    }
    if (!error)
        error = bsd32_v2_rename(temporary, sizeof(temporary) - 1, destination, dest_bytes, 0);
    if (error) (void)bsd32_v2_unlink(temporary, sizeof(temporary) - 1);
    return error;
}
