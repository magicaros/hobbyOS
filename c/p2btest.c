/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Phase 2b C Compiler Test Suite (/C/P2BTEST.C):
 *   1. Function-like #define F(a, b) macros + #if / #elif / defined()
 *   2. union types
 *   3. static local variables (persistent across calls)
 *   4. Local array & struct initializers
 *   5. 2D arrays (indexing & sizeof)
 *   6. Function pointers (direct call, (*fn)(), callback parameter)
 */

#include <hobbyos.h>

#define ADD(a, b) ((a) + (b))
#define MAX2(x, y) ((x) > (y) ? (x) : (y))
#define VER 2

#if defined(__HOBBYOS__) && VER == 1
#define PP_RES 10
#elif defined(__HOBBYOS__) && VER == 2
#define PP_RES 20
#else
#define PP_RES 30
#endif

union WordBytes {
    uint16_t w;
    uint8_t  b[2];
};

struct Vec2 {
    int x;
    int y;
};

static int next_id(void) {
    static int counter = 10;
    counter++;
    return counter;
}

static int fn_add(int a, int b) { return a + b; }
static int fn_mul(int a, int b) { return a * b; }

static int apply_op(int (*op)(int, int), int x, int y) {
    return op(x, y);
}

int main(void) {
    int fail = 0;

    /* 1. Function-like macros & #if/#elif */
    if (PP_RES != 20) fail++;
    if (ADD(15, 27) != 42) fail++;
    if (MAX2(10 + 5, 3 * 4) != 15) fail++;

    /* 2. union */
    {
        union WordBytes u;
        u.w = 0x3412;
        if (sizeof(union WordBytes) != 2) fail++;
        if (u.b[0] != 0x12 || u.b[1] != 0x34) fail++;
    }

    /* 3. static local persistence */
    if (next_id() != 11 || next_id() != 12 || next_id() != 13) fail++;

    /* 4. Local array & struct initializers */
    {
        int nums[4] = { 3, 7, 11 };
        char greeting[8] = "HI";
        struct Vec2 v = { 12, 30 };
        if (nums[0] != 3 || nums[1] != 7 || nums[2] != 11 || nums[3] != 0) fail++;
        if (greeting[0] != 'H' || greeting[1] != 'I' || greeting[2] != 0) fail++;
        if (v.x + v.y != 42) fail++;
    }

    /* 5. 2D arrays */
    {
        int mat[3][4];
        int r, c, sum = 0;
        if (sizeof(mat) != 24) fail++;
        for (r = 0; r < 3; r++) {
            for (c = 0; c < 4; c++) {
                mat[r][c] = r * 4 + c + 1;
            }
        }
        /* sum 1..12 = 78 */
        for (r = 0; r < 3; r++) {
            for (c = 0; c < 4; c++) {
                sum += mat[r][c];
            }
        }
        if (sum != 78 || mat[2][3] != 12) fail++;
    }

    /* 6. Function pointers */
    {
        int (*fp)(int, int) = fn_add;
        if (fp(19, 23) != 42) fail++;
        fp = fn_mul;
        if ((*fp)(6, 7) != 42) fail++;
        if (apply_op(fn_add, 10, 32) != 42) fail++;
        if (apply_op(fn_mul, 3, 14) != 42) fail++;
    }

    if (fail == 0) {
        os_puts("P2BTEST: ALL 6 PHASE 2B FEATURES PASSED!\n");
        return 0;
    }
    os_puts("P2BTEST: FAILED ");
    os_print_int(fail);
    os_puts(" check(s)!\n");
    return fail;
}
