/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_NATIVE32_STDIO_H
#define BSD_NATIVE32_STDIO_H

#include "../../../common/stdio/core.h"

/* Nonblocking v2 input. Clear the stream error before retrying a read
 * that reported EAGAIN. */
extern FILE *const stdin;
int bsd_stdio_v2_stdin_close(void);

#endif
