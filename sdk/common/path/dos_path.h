/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_DOS_PATH_H
#define BSD_DOS_PATH_H
#include <stddef.h>

enum { BSD_DOS_PATH_CAPACITY = sizeof("B:\\12345678.123") };
#define BSD_ASSOCIATIONS_PATH "/etc/associations.ini"
#define BSD_ASSOCIATIONS_FILENAME "ASSOC.INI"

static inline char bsd_dos_upper(char byte)
{
  return byte >= 'a' && byte <= 'z' ? (char)(byte - 'a' + 'A') : byte;
}

static inline int bsd_dos_separator(char byte)
{
  return byte == '\\' || byte == '/';
}

static inline int bsd_dos_name_byte(char byte)
{
  return (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
         byte == '_' || byte == '-' || byte == '$' || byte == '~';
}

/* Canonicalize the drive and leading root/current-directory prefix.
 * The consumer interprets the remaining name for its filesystem profile. */
static inline const char *bsd_dos_root_prefix(const char *input, char path[3])
{
  char drive = 'B';
  if (input[0] && input[1] == ':') {
    drive = bsd_dos_upper(input[0]);
    if (drive < 'A' || drive > 'Z') return NULL;
    input += 2;
  }
  while (bsd_dos_separator(*input)) ++input;
  while (*input == '.' && bsd_dos_separator(input[1])) {
    input += 2;
    while (bsd_dos_separator(*input)) ++input;
  }

  path[0] = drive;
  path[1] = ':';
  path[2] = '\\';
  return input;
}

/* Normalize the current root-only FAT 8.3 application profile. A bare
 * name belongs to B:. Drive letters are interpreted by the file service. */
static inline size_t bsd_dos_path(const char *input, char path[BSD_DOS_PATH_CAPACITY])
{
  const char *alias = BSD_ASSOCIATIONS_PATH;
  size_t equal = 0;
  while (alias[equal] && input[equal] == alias[equal]) ++equal;
  if (!alias[equal] && !input[equal]) input = "B:\\" BSD_ASSOCIATIONS_FILENAME;

  input = bsd_dos_root_prefix(input, path);
  if (!input) return 0;
  size_t used = 3, count = 0, limit = 8;
  while (*input) {
    char byte = bsd_dos_upper(*input++);
    if (byte == '.') {
      if (!count || limit == 3) return 0;
      count = 0;
      limit = 3;
    } else if (!bsd_dos_name_byte(byte) || ++count > limit) return 0;
    path[used++] = byte;
  }
  if (!count && used != 3) return 0;
  path[used] = 0;
  return used;
}
#endif
