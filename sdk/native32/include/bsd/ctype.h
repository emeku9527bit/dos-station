/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_NATIVE32_CTYPE_H
#define BSD_NATIVE32_CTYPE_H

/* ASCII C locale. The standard argument domain is EOF or an unsigned char. */
int isalnum(int c);
int isalpha(int c);
int iscntrl(int c);
int isdigit(int c);
int isgraph(int c);
int islower(int c);
int isprint(int c);
int ispunct(int c);
int isspace(int c);
int isupper(int c);
int isxdigit(int c);
int tolower(int c);
int toupper(int c);

#endif
