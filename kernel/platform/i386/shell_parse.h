/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_SHELL_PARSE_H
#define K32_SHELL_PARSE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <bsd/startup32.h>
#include "../../../sdk/common/path/command_line.h"
#ifdef K32_DOS16
#include "dos16.h"
#endif

#define K32_SHELL_DEFAULT_BUDGET 64u
enum k32_shell_kind {
    SHELL_EMPTY, SHELL_HELP, SHELL_DIR, SHELL_STATUS, SHELL_RUN,
#ifdef K32_DOS16
    SHELL_DOS,
#endif
#if K32_OHCI_TEST == 7
    SHELL_USBTYPE, SHELL_USBMOUNT, SHELL_USBUNMOUNT,
#endif
    SHELL_OPEN, SHELL_ELFTRUST,
};
enum k32_shell_error { SHELL_OK, SHELL_SYNTAX, SHELL_LIMIT };
struct k32_shell_command {
    enum k32_shell_kind kind;
    bool legacy;
    uint32_t budget;
    size_t argc;
    char *argv[BSD32_ARG_MAX];
    size_t lengths[BSD32_ARG_MAX];
#ifdef K32_DOS16
    char dos_tail[K32_DOS_TAIL_MAX];
    size_t dos_tail_size;
    const char *dos_floppy;
#endif
};

/* Tokenizes in place. On success RUN owns views into line until its next edit.
   Even for legacy, argv[0] holds the path. The caller passes argc=0 to legacy. */
enum k32_shell_error k32_shell_parse(struct bsd_command_line *, struct k32_shell_command *);
#endif
