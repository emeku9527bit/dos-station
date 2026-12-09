/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_NATIVE32_STDLIB_H
#define BSD_NATIVE32_STDLIB_H

#include <stddef.h>

long strtol(const char *text, char **end, int base);
unsigned long strtoul(const char *text, char **end, int base);
long long strtoll(const char *text, char **end, int base);
unsigned long long strtoull(const char *text, char **end, int base);
int atoi(const char *text);
/* Native32 x87 profile. Uses the current x87 rounding direction. */
float strtof(const char *text, char **end);
double strtod(const char *text, char **end);

void qsort(void *base, size_t count, size_t size,
           int (*compare)(const void *, const void *));
void *bsearch(const void *key, const void *base, size_t count, size_t size,
              int (*compare)(const void *, const void *));

#endif
