/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_K32_PS2_KEYBOARD_H
#define BSD_K32_PS2_KEYBOARD_H

#include "ps2_pointer.h"

enum { K32_PS2_KEY_UP = 256, K32_PS2_KEY_DOWN, K32_PS2_KEY_RIGHT, K32_PS2_KEY_LEFT };

bool k32_ps2_keyboard_init(void);
int k32_ps2_keyboard_read(void);

bool k32_ps2_pointer_open(void);
bool k32_ps2_pointer_pending(void);
bool k32_ps2_pointer_read(struct k32_ps2_pointer_event *event, bool *lost);

#endif
