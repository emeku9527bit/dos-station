/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_COMMAND_HISTORY_H
#define BSD_COMMAND_HISTORY_H

#include <stddef.h>

enum { COMMAND_LINE_BYTES = 127, COMMAND_HISTORY_LINES = 32 };
enum { COMMAND_KEY_UP = 256, COMMAND_KEY_DOWN, COMMAND_KEY_RIGHT, COMMAND_KEY_LEFT };
enum command_escape { COMMAND_TEXT, COMMAND_ESCAPE, COMMAND_CURSOR, COMMAND_PARAMETERS };

struct command_history {
    char lines[COMMAND_HISTORY_LINES][COMMAND_LINE_BYTES + 1];
    unsigned next, count;
};

/* Record the complete line before command parsing modifies it. */
static inline void command_history_add(struct command_history *history,
                                       const char *line, size_t length)
{
    if (length > COMMAND_LINE_BYTES) return;
    size_t first = 0;
    while (first < length && (line[first] == ' ' || line[first] == '\t')) ++first;
    if (first == length) return;

    char *slot = history->lines[history->next];
    for (size_t i = 0; i < length; ++i) slot[i] = line[i];
    slot[length] = '\0';
    history->next = (history->next + 1) % COMMAND_HISTORY_LINES;
    if (history->count < COMMAND_HISTORY_LINES) ++history->count;
}

static inline const char *command_history_previous(const struct command_history *history,
                                                   unsigned *distance)
{
    if (*distance >= history->count) return NULL;
    ++*distance;
    return history->lines[(history->next + COMMAND_HISTORY_LINES - *distance) % COMMAND_HISTORY_LINES];
}

/* COM1 and PS/2 share byte input. Keep incomplete sequences across reads. */
static inline int command_input_key(enum command_escape *escape, unsigned char key)
{
    enum command_escape previous = *escape;
    *escape = COMMAND_TEXT;
    if (key == '\033') {
        *escape = COMMAND_ESCAPE;
        return 0;
    }
    if (previous == COMMAND_ESCAPE && (key == '[' || key == 'O')) {
        *escape = COMMAND_CURSOR;
        return 0;
    }
    if (previous == COMMAND_CURSOR || previous == COMMAND_PARAMETERS) {
        if (key >= ' ' && key < '@') {
            *escape = COMMAND_PARAMETERS;
            return 0;
        }
        if (key >= '@' && key <= '~')
            return previous == COMMAND_CURSOR && key >= 'A' && key <= 'D' ? COMMAND_KEY_UP + key - 'A' : 0;
    }
    return key;
}

#endif
