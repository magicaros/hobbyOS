/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - <ctype.h>
 */

#ifndef _LIBC_CTYPE_H
#define _LIBC_CTYPE_H

int isalpha(int c);
int isdigit(int c);
int isalnum(int c);
int isxdigit(int c);
int isspace(int c);
int isupper(int c);
int islower(int c);
int isprint(int c);
int iscntrl(int c);
int toupper(int c);
int tolower(int c);

#endif /* _LIBC_CTYPE_H */
