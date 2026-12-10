/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - CP/M-80 Near-Heap Bounds HAL (libc/cpm_heap.c).
 */

#include "inc/sys_hal.h"

extern char _bss_end;

void __sys_heap_bounds(uint16_t *out_base, uint16_t *out_limit) {
    uint16_t bdos_top = *(const uint16_t *)0x0006u;
    uint16_t lo = (uint16_t)&_bss_end;
    uint16_t hi = (bdos_top > 2048u) ? (uint16_t)(bdos_top - 2048u) : lo;
    *out_base  = lo;
    *out_limit = hi;
}
