/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_DOS_FIND_H
#define BSD_DOS_FIND_H
#include <bsd/dos_short_path.h>
#include <bsd/storage.h>

enum {
    BSD_DOS_DTA_BYTES = 43,
    BSD_DOS_SEARCH_SPECIAL = 0x16, BSD_DOS_SEARCH_LABEL = 0x08,
    BSD_DOS_SEARCH_ATTRS = BSD_DOS_SEARCH_SPECIAL | BSD_DOS_SEARCH_LABEL,
    BSD_DOS_SEARCH_CURSOR = 0x03ff, BSD_DOS_SEARCH_ATTR_SHIFT = 9,
    BSD_DOS_SEARCH_TAG = 0x8000, BSD_DOS_SEARCH_DIR_TAG = 0xc000,
    BSD_DOS_SEARCH_TAG_MASK = 0xc000,
};

struct __attribute__((packed)) bsd_dos_find_dta {
    unsigned char mask[11];
    uint64_t context; /* The generation, with the directory ID in the low ten bits for a child. */
    uint16_t position; /* Tag in bits 14–15, attributes in 10–13, next slot in 0–9. */
    uint8_t attributes;
    uint16_t write_time, write_date;
    uint32_t size;
    char name[13];
};
_Static_assert(sizeof(struct bsd_dos_find_dta) == BSD_DOS_DTA_BYTES &&
               offsetof(struct bsd_dos_find_dta, position) == 19 &&
               offsetof(struct bsd_dos_find_dta, attributes) == 21, "DOS search DTA layout");
_Static_assert(K_FAT_ROOT_MAX <= BSD_DOS_SEARCH_CURSOR, "DOS search cursor width");

static inline bool bsd_dos_search_matches(const struct bsd_dos_find_dta *result,
                                          const struct k_fat_dirent *entry, unsigned attributes)
{
    if (entry->attributes & BSD_DOS_SEARCH_SPECIAL & ~attributes) return false;
    for (unsigned i = 0; i < sizeof(result->mask); ++i)
        if (result->mask[i] != '?' && result->mask[i] != bsd_dos_short_upper(entry->short_key[i]))
            return false;
    return true;
}

/* Pass a private root-relative pattern for FindFirst or NULL for FindNext.
 * The first call may split its input at the directory separator. Only a
 * successful search produces a new public result in the DTA. */
static inline uint16_t bsd_dos_find_entry(struct k_fat *volume, char *pattern, unsigned attributes,
                                          struct bsd_dos_find_dta *result, unsigned char raw[32])
{
    uint32_t cursor = 0;
    uint16_t directory = 0;
    if (pattern) {
        result->position = 0;
        if (!volume) return 15;
        char *name = pattern;
        while (*name && *name != '\\') ++name;
        if (*name) {
            *name++ = '\0';
            if (k_fat_dir_lookup(volume, pattern, &directory)) return 3;
        } else name = pattern;
        int error = bsd_dos_short_key(name, result->mask, true);
        if (error) return (uint16_t)error;
        attributes &= BSD_DOS_SEARCH_ATTRS;
        result->context = volume->directory_generation;
        if (directory) {
            if (result->context > (UINT64_MAX >> 10)) return 18;
            result->context = (result->context << 10) | directory;
        }
    } else {
        if (!volume) return 18;
        unsigned tag = result->position & BSD_DOS_SEARCH_TAG_MASK;
        if (tag == BSD_DOS_SEARCH_DIR_TAG) {
            directory = result->context & BSD_DOS_SEARCH_CURSOR;
            if (!directory) return 18;
        } else if (tag != BSD_DOS_SEARCH_TAG) return 18;
        cursor = result->position & BSD_DOS_SEARCH_CURSOR;
        if (!cursor) return 18;
        attributes = (result->position >> BSD_DOS_SEARCH_ATTR_SHIFT) & BSD_DOS_SEARCH_ATTRS;
    }

    bool label = (attributes & BSD_DOS_SEARCH_LABEL) != 0;
    enum k_fat_dir_mode mode = label ? K_FAT_DIR_LABEL : K_FAT_DIR_DOS;
    uint64_t generation = directory ? result->context >> 10 : result->context;
    struct k_fat_dirent entry;
    do {
        int error = k_fat_dir_next_entry(volume, generation, directory, &cursor, mode, &entry, raw);
        if (error) {
            result->position = 0;
            return error == K_ENOENT || error == K_ESTALE || error == K_EINVAL ? 18 : 30;
        }
    } while (!bsd_dos_search_matches(result, &entry, label ? 0 : attributes));

    unsigned tag = directory ? BSD_DOS_SEARCH_DIR_TAG : BSD_DOS_SEARCH_TAG;
    result->position = tag | (attributes << BSD_DOS_SEARCH_ATTR_SHIFT) | cursor;
    result->attributes = entry.attributes;
    result->write_time = entry.write_time;
    result->write_date = entry.write_date;
    result->size = entry.size;
    memset(result->name, 0, sizeof(result->name));
    bsd_dos_format_short_name(entry.short_key, result->name);
    return 0;
}

static inline uint16_t bsd_dos_find(struct k_fat *volume, char *pattern, unsigned attributes,
                                    struct bsd_dos_find_dta *result)
{
    return bsd_dos_find_entry(volume, pattern, attributes, result, NULL);
}
#endif
