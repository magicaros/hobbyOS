/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - Near-Heap Bounds HAL (libc/sys_heap.c).
 */

#include "inc/sys_hal.h"

extern char _bss_end;

void __sys_heap_bounds(uint16_t *out_base, uint16_t *out_limit) {
    uint16_t sp_approx = (uint16_t)&out_base;
    uint16_t bss_e = (uint16_t)&_bss_end;

    if (sp_approx >= 0xE800u) {
        /* Flat .BIN: stack at 0xFFFE, heap between __bss_end and SP - 4 KB */
        *out_base  = bss_e;
        *out_limit = (uint16_t)(sp_approx - 4096u);
    } else {
        /* MZ .EXE: stack grows down from e_sp toward __bss_end; heap sits above stack to 0xFE00 */
        uint16_t lo = (uint16_t)(sp_approx + 1024u);
        *out_base  = lo;
        *out_limit = (lo < 0xFE00u) ? 0xFE00u : lo;
    }
}
