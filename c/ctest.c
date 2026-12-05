/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Comprehensive Phase 1 C Compiler Test Suite (/C/CTEST.C).
 */

#include <hobbyos.h>

#define MAGIC_VAL 42
#ifdef __HOBBYOS__
#define TARGET_OK 1
#else
#define TARGET_OK 0
#endif

enum Color {
    COL_RED = 10,
    COL_GREEN,
    COL_BLUE = 20
};

struct Point {
    int x;
    int y;
    char tag;
};

typedef struct Point Point;

int g_arr[4] = { 10, 20, 30, 40 };
char g_msg[] = "OK";
int g_bss_var;

static int fib(int n) {
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}

static int sum_points(Point *pts, int count) {
    int i, total = 0;
    for (i = 0; i < count; i++) {
        total += pts[i].x + (pts + i)->y;
    }
    return total;
}

static int test_switch(int v) {
    int r = 0;
    switch (v) {
        case 1: r = 10; break;
        case 2:
        case 3: r = 30; break;
        default: r = 99; break;
    }
    return r;
}

int main(void) {
    int fail = 0;
    int a = 15, b = 4, c;
    unsigned int u = 50000u;
    int *p;
    Point pts[2];
    int i, acc;

    /* 1. Preprocessor & enum */
    if (TARGET_OK != 1 || MAGIC_VAL != 42) fail++;
    if (COL_RED != 10 || COL_GREEN != 11 || COL_BLUE != 20) fail++;

    /* 2. Arithmetic, signed/unsigned, bitwise, shifts */
    if (a + b != 19 || a - b != 11 || a * b != 60) fail++;
    if (a / b != 3 || a % b != 3) fail++;
    if ((u / 100u) != 500u) fail++;
    if (((1 << 4) | 3) != 19 || (19 & 7) != 3 || (0x55 ^ 0x0F) != 0x5A) fail++;
    if ((32 >> 2) != 8) fail++;

    /* 3. Pre/post ++/-- and compound assignment */
    c = 10;
    if (c++ != 10 || c != 11) fail++;
    if (++c != 12 || c != 12) fail++;
    c += 8;
    c -= 5;
    if (c != 15) fail++;

    /* 4. Globals, BSS zeroing, pointers, arrays */
    if (g_bss_var != 0) fail++;
    g_bss_var = 123;
    if (g_bss_var != 123) fail++;
    p = g_arr;
    if (*(p + 2) != 30 || p[3] != 40) fail++;
    if (strlen(g_msg) != 2 || strcmp(g_msg, "OK") != 0) fail++;

    /* 5. Structs, typedef, sizeof */
    pts[0].x = 5;  pts[0].y = 7;  pts[0].tag = 'A';
    pts[1].x = 10; pts[1].y = 20; pts[1].tag = 'B';
    if (sum_points(pts, 2) != 42) fail++;
    if (sizeof(Point) != 5 || sizeof(int) != 2 || sizeof(char) != 1) fail++;

    /* 6. Loops, break, continue, do..while */
    acc = 0;
    i = 0;
    while (i < 10) {
        i++;
        if (i == 5) continue;
        if (i == 8) break;
        acc += i;
    }
    /* 1+2+3+4+6+7 = 23 */
    if (acc != 23) fail++;

    acc = 0;
    i = 3;
    do {
        acc += i;
        i--;
    } while (i > 0);
    if (acc != 6) fail++;

    /* 7. Switch, short-circuit &&/||, ternary, recursion */
    if (test_switch(1) != 10 || test_switch(2) != 30 || test_switch(9) != 99) fail++;
    c = 0;
    if ((0 && ++c) || (1 || ++c)) {
        if (c != 0) fail++;
    } else {
        fail++;
    }
    if ((a > b ? 100 : 200) != 100) fail++;
    if (fib(10) != 55) fail++;

    if (fail == 0) {
        os_puts("CTEST: ALL TESTS PASSED!\n");
        return 0;
    }
    os_puts("CTEST: FAILED ");
    os_print_int(fail);
    os_puts(" test(s)!\n");
    return fail;
}
