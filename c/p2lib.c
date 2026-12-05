/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Phase 2a multi-file helper module (/C/P2LIB.C).
 */

#include <hobbyos.h>

long g_base_val = 100000L;

long mul_add_long(long a, long b, int c) {
    return a * b + c;
}

unsigned long div_mod_check(unsigned long x, unsigned long y) {
    unsigned long q = x / y;
    unsigned long r = x % y;
    return q * y + r;
}
