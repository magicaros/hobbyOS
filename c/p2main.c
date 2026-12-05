/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Phase 2a Multi-File + 32-bit long + File/Far-Memory Test (/C/P2MAIN.C):
 *   cc -v /C/P2MAIN.C /C/P2LIB.C -o /P2TEST.BIN
 *   /P2TEST.BIN
 */

#include <hobbyos.h>

extern long g_base_val;
extern long mul_add_long(long a, long b, int c);
extern unsigned long div_mod_check(unsigned long x, unsigned long y);

int main(void) {
    int fail = 0;
    long a, b, c;
    unsigned long u;
    long ksz;
    uint16_t seg;
    char wbuf[16];
    char rbuf[16];

    /* 1. Multi-file global long & 32-bit arithmetic */
    if (g_base_val != 100000L) fail++;
    a = 123456L;
    b = -54321L;
    c = a + b;
    if (c != 69135L) fail++;
    if (mul_add_long(1000L, 250L, 42) != 250042L) fail++;
    if ((-100000L / 300L) != -333L) fail++;
    if ((-100000L % 300L) != -100L) fail++;
    if (div_mod_check(1000000UL, 777UL) != 1000000UL) fail++;

    /* 2. 32-bit shifts & comparisons */
    u = 1UL << 20;
    if (u != 1048576UL) fail++;
    if ((u >> 10) != 1024UL) fail++;
    if (!(-1L < 0L) || !(100000L > 99999L)) fail++;
    if (0xFFFF0000UL < 100UL) fail++;

    /* 3. File I/O & 32-bit file size */
    ksz = os_file_size("/KERNEL.BIN");
    if (ksz < 40000L || ksz > 65536L) fail++;

    strcpy(wbuf, "Phase2a-OK!");
    os_file_delete("/P2TMP.TXT");
    if (os_file_write("/P2TMP.TXT", wbuf, 11) != 11) fail++;
    memset(rbuf, 0, 16);
    if (os_file_read_offset("/P2TMP.TXT", rbuf, 5, 6UL) != 5) fail++;
    if (strcmp(rbuf, "a-OK!") != 0) fail++;
    os_file_delete("/P2TMP.TXT");

    /* 4. Far MCB memory helpers */
    seg = os_mem_alloc(4);
    if (seg == 0) {
        fail++;
    } else {
        far_poke16(seg, 0, 0x1234);
        far_poke8(seg, 2, 0x5A);
        if (far_peek16(seg, 0) != 0x1234 || far_peek8(seg, 2) != 0x5A) fail++;
        far_copy_out(seg, 16, wbuf, 12);
        memset(rbuf, 0, 16);
        far_copy_in(rbuf, seg, 16, 12);
        if (strcmp(rbuf, "Phase2a-OK!") != 0) fail++;
        os_mem_free(seg);
    }

    if (fail == 0) {
        os_puts("P2TEST: ALL PASSED! KERNEL.BIN=");
        os_print_long(ksz);
        os_puts(" bytes\n");
        return 0;
    }
    os_puts("P2TEST: FAILED ");
    os_print_int(fail);
    os_puts(" check(s)!\n");
    return fail;
}
