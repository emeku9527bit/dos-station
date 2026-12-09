/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_COMMAND_LINE_H
#define BSD_COMMAND_LINE_H
#include <stdbool.h>
#include <stddef.h>

#define BSD_COMMAND_LINE_MAX 4160u

enum bsd_line_edit { BSD_LINE_IGNORE, BSD_LINE_ECHO, BSD_LINE_ERASE, BSD_LINE_EOL, BSD_LINE_DROPPED };
struct bsd_command_line {
    char bytes[BSD_COMMAND_LINE_MAX + 1];
    size_t length;
    bool discard, after_cr;
};

/* EOL and DROPPED require reset before more input. Reset preserves CRLF state. */
static inline enum bsd_line_edit bsd_line_feed(struct bsd_command_line *line, unsigned char byte)
{
    bool skip_lf = line->after_cr && byte == '\n';
    line->after_cr = byte == '\r';
    if (skip_lf) return BSD_LINE_IGNORE;
    if (byte == '\r' || byte == '\n')
        return line->discard ? BSD_LINE_DROPPED : BSD_LINE_EOL;
    if (line->discard) return BSD_LINE_IGNORE;
    if (byte == '\b' || byte == 127) {
        if (!line->length) return BSD_LINE_IGNORE;
        --line->length;
        return BSD_LINE_ERASE;
    }
    if ((byte < ' ' && byte != '\t') || line->length == BSD_COMMAND_LINE_MAX) {
        line->discard = true;
        return BSD_LINE_IGNORE;
    }
    line->bytes[line->length++] = (char)byte;
    return BSD_LINE_ECHO;
}

static inline void bsd_line_reset(struct bsd_command_line *line)
{
    line->length = 0;
    line->discard = false;
}

struct bsd_command_cursor { char *read, *write, *end; };
struct bsd_command_token {
    char *text;
    size_t length;
    const char *tail;
    char separator;
};
enum bsd_token_result { BSD_TOKEN_END, BSD_TOKEN_OK, BSD_TOKEN_INVALID };

static inline bool bsd_command_space(char byte)
{
    return byte == ' ' || byte == '\t';
}

/* Tokenize in place. Save the original separator for the DOS command tail. */
static inline enum bsd_token_result bsd_command_next(struct bsd_command_cursor *cursor,
                                                      struct bsd_command_token *out)
{
    char *read = cursor->read, *write = cursor->write;
    while (read < cursor->end && bsd_command_space(*read)) ++read;
    if (read == cursor->end) return BSD_TOKEN_END;
    char *text = write;
    bool quoted = false;
    while (read < cursor->end && (quoted || !bsd_command_space(*read))) {
        char byte = *read++;
        if (byte == '"') quoted = !quoted;
        else if (!byte) return BSD_TOKEN_INVALID;
        else *write++ = byte;
    }
    if (quoted) return BSD_TOKEN_INVALID;
    *out = (struct bsd_command_token){text, (size_t)(write - text), read, read == cursor->end ? 0 : *read};
    if (read < cursor->end) ++read;
    *write++ = 0;
    cursor->read = read;
    cursor->write = write;
    return BSD_TOKEN_OK;
}
#endif
