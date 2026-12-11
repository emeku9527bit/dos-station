/* SPDX-License-Identifier: BSD-2-Clause */
#include "shell_parse.h"
#include "user32.h"

static char upper(char c)
{
    return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
}

static const char *after_prefix(const char *str, const char *prefix)
{
    while (*prefix)
        if (upper(*str++) != *prefix++) return NULL;
    return str;
}

static bool equal(const char *str, const char *word)
{
    const char *rest = after_prefix(str, word);
    return rest && !*rest;
}

static bool path_ok(const char *str, const char *suffix)
{
    const char *name = after_prefix(str, "B:\\");
#if K32_OHCI_TEST == 7
    if (!name) name = after_prefix(str, "C:\\");
#endif
    if (!name) return false;
    size_t n = 0;
    for (; name[n] && name[n] != '.'; ++n) {
        char c = upper(name[n]);
        if (n == 8 || !((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                       c == '_' || c == '-' || c == '$' || c == '~'))
            return false;
    }
    return n && equal(name + n, suffix);
}

static bool budget_value(const char *value, uint32_t *out)
{
    uint32_t n = 0;
    for (; *value; ++value) {
        if (*value < '0' || *value > '9') return false;
        n = n * 10 + (*value - '0');
        if (n > K32_USER_MAX_BUDGET) return false;
    }
    *out = n;
    return n != 0;
}

enum k32_shell_error k32_shell_parse(struct bsd_command_line *line, struct k32_shell_command *out)
{
    *out = (struct k32_shell_command){0};
    if (line->discard || line->length > BSD_COMMAND_LINE_MAX) return SHELL_LIMIT;
    struct bsd_command_cursor cursor = {line->bytes, line->bytes, line->bytes + line->length};
    enum k32_shell_kind kind = SHELL_EMPTY;
    bool chosen = false, has_budget = false;
    size_t bytes = 0;
    out->budget = K32_SHELL_DEFAULT_BUDGET;
    for (;;) {
        struct bsd_command_token word;
        enum bsd_token_result result = bsd_command_next(&cursor, &word);
        if (result == BSD_TOKEN_END) break;
        if (result == BSD_TOKEN_INVALID) return SHELL_SYNTAX;
        char *token = word.text;
        size_t length = word.length;
        if (!chosen) {
            if (equal(token, "HELP")) kind = SHELL_HELP;
            else if (equal(token, "DIR")) kind = SHELL_DIR;
            else if (equal(token, "STATUS")) kind = SHELL_STATUS;
            else if (equal(token, "RUN")) kind = SHELL_RUN;
            else if (equal(token, "OPEN")) kind = SHELL_OPEN;
            else if (equal(token, "ELFTRUST")) kind = SHELL_ELFTRUST;
#ifdef K32_DOS16
            else if (equal(token, "DOS")) kind = SHELL_DOS;
#endif
#if K32_OHCI_TEST == 7
            else if (equal(token, "USBTYPE")) kind = SHELL_USBTYPE;
            else if (equal(token, "USBMOUNT")) kind = SHELL_USBMOUNT;
            else if (equal(token, "USBUNMOUNT")) kind = SHELL_USBUNMOUNT;
#endif
            else return SHELL_SYNTAX;
            chosen = true;
            continue;
        }
        if (!out->argc && (kind == SHELL_OPEN || kind == SHELL_RUN)) {
            const char *value = after_prefix(token, "/BUDGET:");
            if (value) {
                if (has_budget || !budget_value(value, &out->budget)) return SHELL_SYNTAX;
                has_budget = true;
                continue;
            }
        }
        if (kind == SHELL_OPEN) {
            if (out->argc || !length) return SHELL_SYNTAX;
            out->argv[0] = token;
            out->lengths[0] = length;
            out->argc = 1;
            continue;
        }
        if (kind == SHELL_ELFTRUST) {
            if (out->argc == 3 || !length) return SHELL_SYNTAX;
            if (!out->argc)
                for (char *p = token; *p; ++p) *p = upper(*p);
            out->argv[out->argc++] = token;
            continue;
        }
#ifdef K32_DOS16
        if (kind == SHELL_DOS) {
            const char *floppy = after_prefix(token, "/FLOPPY:");
            if (floppy) {
                if (out->dos_floppy || !path_ok(floppy, ".IMA")) return SHELL_SYNTAX;
                out->dos_floppy = floppy;
                continue;
            }
            if (!path_ok(token, ".COM")) return SHELL_SYNTAX;
            out->dos_tail_size = cursor.end - word.tail;
            if (out->dos_tail_size > K32_DOS_TAIL_MAX) return SHELL_LIMIT;
            if (word.separator) {
                out->dos_tail[0] = word.separator;
                for (size_t i = 1; i < out->dos_tail_size; ++i)
                    out->dos_tail[i] = word.tail[i];
            }
            out->kind = kind;
            out->argv[0] = token;
            out->argc = 1;
            return SHELL_OK;
        }
#endif
#if K32_OHCI_TEST == 7
        if (kind == SHELL_USBTYPE) {
            if (out->argc || !length || length > 12) return SHELL_SYNTAX;
            out->argv[0] = token;
            out->lengths[0] = length;
            out->argc = 1;
            continue;
        }
#endif
        if (kind != SHELL_RUN) return SHELL_SYNTAX;
        if (!out->argc && token[0] == '/') {
            if (!out->legacy && equal(token, "/LEGACY")) out->legacy = true;
            else return SHELL_SYNTAX;
            continue;
        }
        if (out->argc ? out->legacy : !path_ok(token, ".ELF")) return SHELL_SYNTAX;
        bytes += length + 1;
        if (out->argc == BSD32_ARG_MAX || bytes > BSD32_ARG_BYTES_MAX) return SHELL_LIMIT;
        out->argv[out->argc] = token;
        out->lengths[out->argc++] = length;
    }
    if ((kind == SHELL_RUN || kind == SHELL_OPEN) && !out->argc) return SHELL_SYNTAX;
#ifdef K32_DOS16
    if (kind == SHELL_DOS) return SHELL_SYNTAX;
#endif
#if K32_OHCI_TEST == 7
    if (kind == SHELL_USBTYPE && !out->argc) return SHELL_SYNTAX;
#endif
    out->kind = kind;
    return SHELL_OK;
}
