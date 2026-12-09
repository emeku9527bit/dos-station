/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_ASSOCIATIONS_H
#define BSD_ASSOCIATIONS_H
#include "dos_path.h"

enum {
  ASSOCIATION_FOUND = 1, ASSOCIATION_MISSING = 0, ASSOCIATION_INVALID = -1,
  ASSOCIATION_MAX_BYTES = 1024,
};

/* The caller has already normalized a non-root DOS path. */
static inline const char *association_extension(const char *path)
{
  const char *extension = path + 3;
  while (*extension && *extension != '.') ++extension;
  return *extension ? extension + 1 : NULL;
}

static int ini_space(char byte)
{
  return byte == ' ' || byte == '\t' || byte == '\r';
}

static int ini_equal(const char *begin, const char *end, const char *upper)
{
  while (begin < end && *upper && bsd_dos_upper(*begin) == *upper) {
    ++begin;
    ++upper;
  }
  return begin == end && !*upper;
}

/* Values are executable names only. The requested file is the sole argument. */
static int find_association(const char *data, size_t size, const char *ext, char program[13])
{
  const char *end = data + size;
  int section = 0, found = ASSOCIATION_MISSING;
  while (data < end) {
    const char *begin = data;
    while (data < end && *data != '\n') ++data;
    const char *last = data;
    if (data < end) ++data;
    while (begin < last && ini_space(*begin)) ++begin;
    while (begin < last && ini_space(last[-1])) --last;
    if (begin == last || *begin == '#' || *begin == ';') continue;
    if (ini_equal(begin, last, "[ASSOCIATIONS]")) {
      if (section) return ASSOCIATION_INVALID;
      section = 1;
      continue;
    }
    if (!section) return ASSOCIATION_INVALID;

    const char *equals = begin;
    while (equals < last && *equals != '=') ++equals;
    if (equals == last) return ASSOCIATION_INVALID;
    const char *key_end = equals;
    while (begin < key_end && ini_space(key_end[-1])) --key_end;
    if (key_end == begin || key_end - begin > 3) return ASSOCIATION_INVALID;
    for (const char *key = begin; key < key_end; ++key)
      if (!bsd_dos_name_byte(bsd_dos_upper(*key))) return ASSOCIATION_INVALID;

    const char *value = equals + 1;
    while (value < last && ini_space(*value)) ++value;
    size_t length = (size_t)(last - value);
    if (length < 5 || length > 12) return ASSOCIATION_INVALID;
    char name[13];
    for (size_t i = 0; i < length; ++i) {
      if (!value[i] || bsd_dos_separator(value[i]) || value[i] == ':') return ASSOCIATION_INVALID;
      name[i] = value[i];
    }
    name[length] = 0;
    char path[BSD_DOS_PATH_CAPACITY];
    size_t used = bsd_dos_path(name, path);
    if (used != length + 3 || !ini_equal(path + used - 4, path + used, ".ELF"))
      return ASSOCIATION_INVALID;
    if (ini_equal(begin, key_end, ext)) {
      if (found) return ASSOCIATION_INVALID;
      for (size_t i = 0; i <= length; ++i) program[i] = path[i + 3];
      found = ASSOCIATION_FOUND;
    }
  }
  return section ? found : ASSOCIATION_INVALID;
}
#endif
