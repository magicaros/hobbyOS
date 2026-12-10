/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - <ctype.h> (target-independent).
 */

#include "inc/ctype.h"

int isupper(int c)  { return (c >= 'A' && c <= 'Z'); }
int islower(int c)  { return (c >= 'a' && c <= 'z'); }
int isalpha(int c)  { return isupper(c) || islower(c); }
int isdigit(int c)  { return (c >= '0' && c <= '9'); }
int isalnum(int c)  { return isalpha(c) || isdigit(c); }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int isspace(int c)  { return (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'); }
int isprint(int c)  { return (c >= 0x20 && c <= 0x7E); }
int iscntrl(int c)  { return ((c >= 0 && c < 0x20) || c == 0x7F); }
int toupper(int c)  { return islower(c) ? (c - 'a' + 'A') : c; }
int tolower(int c)  { return isupper(c) ? (c - 'A' + 'a') : c; }
