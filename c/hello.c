/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Native hobbyOS C Hello World sample:
 *   cc -v /C/HELLO.C -o /HELLO_C.BIN
 *   /HELLO_C.BIN
 */

#include <hobbyos.h>

int main(void) {
    os_puts("Hello from native hobbyOS C (CC.EXE)!\n");
    os_puts("Free conventional RAM: ");
    os_print_uint(os_mem_avail() >> 6);
    os_puts(" KB\n");
    return 0;
}
