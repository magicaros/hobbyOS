/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - Lightweight console I/O (putchar, getchar, puts).
 */

#include "inc/stdio.h"
#include "inc/sys_hal.h"

int putchar(int c) {
    __sys_putc(c);
    return (unsigned char)c;
}

int getchar(void) {
    return __sys_getc();
}

int puts(const char *s) {
    while (*s) __sys_putc((unsigned char)*s++);
    __sys_putc('\n');
    return 0;
}
