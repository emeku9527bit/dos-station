/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_NATIVE32_ERRNO_H
#define BSD_NATIVE32_ERRNO_H

#define EIO 5
#define EAGAIN 11
#define ENOMEM 12
#define EINVAL 22
#define ERANGE 34

extern int bsd_heap_errno;
#define errno bsd_heap_errno

#endif
