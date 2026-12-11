/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_VM86_FLAGS_H
#define K32_VM86_FLAGS_H
#include <stdbool.h>
#include <stdint.h>

enum { K32_VM86_USER_FLAGS = 0x0cd5, K32_VM86_VIRTUAL_IF = 0x0200 };

/* Keep physical IF set, IOPL zero and debugging/task-switch controls off.
 * A refusal must not modify the caller's output. */
static inline bool k32_vm86_popf_result(uint32_t current, uint16_t requested,
                                        uint32_t *result, bool *virtual_if)
{
    if (requested & 0x7100u) return false;
    *result = (current & ~K32_VM86_USER_FLAGS) | (requested & K32_VM86_USER_FLAGS);
    *virtual_if = (requested & K32_VM86_VIRTUAL_IF) != 0;
    return true;
}
#endif
