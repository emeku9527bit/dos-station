/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_DOS_SHORT_PATH_H
#define BSD_DOS_SHORT_PATH_H
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

enum { BSD_DOS_PATH_BYTES = 64 };

static inline unsigned char bsd_dos_short_upper(unsigned char ch)
{
    return ch >= 'a' && ch <= 'z' ? ch - 'a' + 'A' : ch;
}

/* Project a canonical path through the DOS filename case table. */
static inline void bsd_dos_path_uppercase_cp437(char *path, size_t size,
                                              const unsigned char upper[128])
{
    for (size_t i = 0; i < size; ++i) {
        unsigned char byte = (unsigned char)path[i];
        path[i] = byte < 0x80 ? bsd_dos_short_upper(byte) : upper[byte - 0x80];
    }
}

/* A DOS search mask uses the same eight-character stem and three-character
 * extension as a FAT short key. '*' fills the rest of its current field. */
static inline int bsd_dos_short_key(const char *name, unsigned char key[11], bool wildcards)
{
    unsigned index = 0, end = 8;
    bool star = false;
    if (!*name) return 2;
    memset(key, ' ', 11);
    for (; *name; ++name) {
        unsigned char ch = *name;
        if (ch == '.') {
            if (!index || end == 11) return 2;
            index = 8;
            end = 11;
            star = false;
            continue;
        }
        if (ch == '\\' || ch == '/') return 3;
        if (!wildcards && (ch == '*' || ch == '?')) return 2;
        if (ch <= ' ' || ch == 0x7f) return 2;
        for (const char *invalid = "\"+:;<=>[]|,"; *invalid; ++invalid)
            if (ch == (unsigned char)*invalid) return 2;
        if (star) continue;
        if (ch == '*') {
            star = true;
            while (index < end) key[index++] = '?';
            continue;
        }
        if (index == end) return 2;
        key[index++] = bsd_dos_short_upper(ch);
    }
    return 0;
}

static inline size_t bsd_dos_format_short_name(const unsigned char key[11], char name[13])
{
    size_t length = 0;
    for (unsigned i = 0; i < 8; ++i)
        if (key[i] != ' ') name[length++] = key[i];
    size_t stem_length = length;
    for (unsigned i = 8; i < 11; ++i) {
        if (key[i] == ' ') continue;
        if (length == stem_length) name[length++] = '.';
        name[length++] = key[i];
    }
    name[length] = '\0';
    return length;
}

static inline bool bsd_dos_short_separator(unsigned char ch)
{
    return ch == '\\' || ch == '/';
}

/* The caller supplies bounded, terminated input and a canonical B: cwd
 * relative to the root. The reported byte count includes the terminator. */
static inline int bsd_dos_normalize_b_path(const char *path, bool default_on_b, const char *cwd,
                                          char canonical[BSD_DOS_PATH_BYTES], size_t *written)
{
    bool on_b = default_on_b;
    if (*path && path[1] == ':') {
        on_b = bsd_dos_short_upper(path[0]) == 'B';
        path += 2;
    }
    if (!on_b) return 15;
    memcpy(canonical, "B:\\", 3);
    size_t length = 3;
    if (!bsd_dos_short_separator(*path)) {
        size_t cwd_size = strlen(cwd);
        if (cwd_size >= BSD_DOS_PATH_BYTES - length) return 3;
        memcpy(canonical + length, cwd, cwd_size);
        length += cwd_size;
    }
    while (*path) {
        if (bsd_dos_short_separator(*path)) {
            ++path;
            continue;
        }
        size_t count = 0;
        while (path[count] && !bsd_dos_short_separator(path[count])) ++count;
        if (count > 12) return 3;
        if (path[0] == '.' && (count == 1 || (count == 2 && path[1] == '.'))) {
            if (count == 2) {
                while (length > 3 && canonical[length - 1] != '\\') --length;
                if (length > 3) --length;
            }
        } else {
            char component[13];
            unsigned char key[11];
            memcpy(component, path, count);
            component[count] = '\0';
            int error = bsd_dos_short_key(component, key, false);
            if (error) return error;
            size_t component_size = bsd_dos_format_short_name(key, component);
            size_t separation = length > 3 ? 1 : 0;
            if (length + separation + component_size >= BSD_DOS_PATH_BYTES) return 3;
            if (separation) canonical[length++] = '\\';
            memcpy(canonical + length, component, component_size);
            length += component_size;
        }
        path += count;
    }
    canonical[length] = '\0';
    *written = length + 1;
    return 0;
}
#endif
