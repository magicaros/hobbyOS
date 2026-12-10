/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - Console & Process HAL (libc/sys_con.c).
 */

#include "inc/sys_hal.h"
#include "../lib/hobbyos.h"

void __sys_exit(int code) {
    os_exit(code);
}

void __sys_putc(int c) {
    os_putc((char)c);
}

int __sys_getc(void) {
    uint16_t k = os_getc();
    return (int)(k & 0xFFu);
}
