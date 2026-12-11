/* SPDX-License-Identifier: BSD-2-Clause */
#include "console.h"
#include "ps2_keyboard.h"
#include "shell_serial.h"
#include "../x86/text_console.h"

static struct x86_text_console screen;
static bool keyboard_ready, serial_ready;
static const char *key_tail;
static int buffered = K32_SERIAL_EMPTY;

bool k32_console_init(void)
{
    serial_ready = k32_serial_init();
    keyboard_ready = k32_ps2_keyboard_init();
    return serial_ready || keyboard_ready;
}

void k32_console_attach(const struct k_framebuffer *framebuffer)
{
    x86_text_console_init(&screen, framebuffer);
}

void k32_console_show_text(void)
{
    x86_text_console_show(&screen);
}

void k32_console_show_graphics(void)
{
    /* Preserve the graphics frame while continuing to record console output. */
    screen.visible = false;
}

static int read_input(void)
{
    /* Deliver the whole keyboard sequence before polling another source. */
    if (key_tail && *key_tail) return *key_tail++;
    int serial = k32_serial_read_foreground();
    if (serial == K32_SERIAL_DISABLED && serial_ready) {
        serial_ready = false;
        /* Resynchronize an unfinished serial line before switching inputs. */
        if (keyboard_ready) return K32_SERIAL_LOSS;
    }
    if (serial >= 0 || serial == K32_SERIAL_LOSS || !keyboard_ready) return serial;
    int key = k32_ps2_keyboard_read();
    static const char *const cursor_keys[] = {"[A", "[B", "[C", "[D"};
    if (key >= K32_PS2_KEY_UP && key <= K32_PS2_KEY_LEFT) {
        key_tail = cursor_keys[key - K32_PS2_KEY_UP];
        return '\033';
    }
    return key;
}

int k32_console_read(void)
{
    if (buffered == K32_SERIAL_EMPTY) return read_input();
    int value = buffered;
    buffered = K32_SERIAL_EMPTY;
    return value;
}

int k32_console_peek(void)
{
    if (buffered != K32_SERIAL_EMPTY) return buffered;
    int value = read_input();
    if (value != K32_SERIAL_DISABLED) buffered = value;
    return value;
}

int k32_console_input_state(void)
{
    int value = k32_console_peek();
    return value == K32_SERIAL_EMPTY || value == K32_SERIAL_DISABLED ? value : 0;
}

bool k32_console_reset_input(void)
{
    serial_ready = k32_serial_reset_input();
    key_tail = NULL;
    buffered = K32_SERIAL_EMPTY;
    if (keyboard_ready)
        for (unsigned i = 0; i < 32 && k32_ps2_keyboard_read() >= 0; ++i) {}
    return serial_ready || keyboard_ready;
}

void k32_console_write(const char *bytes, size_t length)
{
    k32_serial_write(bytes, length);
    x86_text_console_write(&screen, bytes, length);
}
