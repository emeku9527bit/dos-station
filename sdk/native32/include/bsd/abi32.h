/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_ABI32_H
#define BSD_ABI32_H
#include "bsd32-syscalls.h"

#define BSD32_GATE 0x80
#define BSD32_VERSION 1
#define BSD32_CONSOLE 1
#define BSD32_WRITE_MAX 4096
#define BSD32_EFAULT (-14)
#define BSD32_EINVAL (-22)
#define BSD32_ERANGE (-34)
#define BSD32_ENOSYS (-38)
#endif
