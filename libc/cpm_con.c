/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - CP/M-80 Console & Process HAL (libc/cpm_con.c).
 */

#include "inc/sys_hal.h"

extern uint16_t cpm_bdos(int fn, uint16_t de);

void __sys_exit(int code) {
    (void)code;
    cpm_bdos(0, 0u);
}

void __sys_putc(int c) {
    if (c == '\n') cpm_bdos(2, (uint16_t)'\r');
    cpm_bdos(2, (uint16_t)(uint8_t)c);
}

int __sys_getc(void) {
    return (int)(cpm_bdos(1, 0u) & 0xFFu);
}
