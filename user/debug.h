/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Native 8086 Debugger (DEBUG.BIN) - Shared definitions.
 */

#ifndef HOBBYOS_DEBUG_H
#define HOBBYOS_DEBUG_H

#include "../include/hobbyos.h"

#define DBG_STOP_STEP  1
#define DBG_STOP_BP    3
#define DBG_STOP_EXIT  0x21

typedef struct {
    uint16_t ax;          /* +0  */
    uint16_t bx;          /* +2  */
    uint16_t cx;          /* +4  */
    uint16_t dx;          /* +6  */
    uint16_t si;          /* +8  */
    uint16_t di;          /* +10 */
    uint16_t bp;          /* +12 */
    uint16_t sp;          /* +14 */
    uint16_t ds;          /* +16 */
    uint16_t es;          /* +18 */
    uint16_t ss;          /* +20 */
    uint16_t cs;          /* +22 */
    uint16_t ip;          /* +24 */
    uint16_t flags;       /* +26 */
    uint16_t stop_reason; /* +28 */
    uint16_t exit_code;   /* +30 */
} dbg_regs_t;

extern dbg_regs_t g_dbg_regs;

/* Assembly context switch & I/O helpers (user/debug_stub.asm) */
void    dbg_run_target(void);
uint8_t dbg_inb(uint16_t port);
void    dbg_outb(uint16_t port, uint8_t val);

/* 8086 Disassembler (user/debug_dis.c) */
uint16_t dbg_disasm(uint16_t seg, uint16_t off, char *out, uint16_t max_len);
int      dbg_is_step_over(uint16_t seg, uint16_t off, uint16_t *out_next_off);

#endif /* HOBBYOS_DEBUG_H */
