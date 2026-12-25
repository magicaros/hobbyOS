/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * PMTEST — HOBX 16-bit 286 Protected-Mode Ring 3 Verification Suite (/BIN/PMTEST.EXE).
 * Tests Ring 3 execution, >1 MB extended memory allocation & verification,
 * INT 0x21 file I/O reflection, BDA hardware selector access, and optional
 * /gp General Protection Fault trapping.
 */

#include <hobx.h>

#define TEST_SEG_COUNT 20  /* 20 * 64 KB = 1,280 KB (> 1 MB!) */

static uint16_t s_sels[TEST_SEG_COUNT];
static char     s_args[128];

static void print_u16(uint16_t v) {
    char buf[8];
    int i = 0;
    if (v == 0) {
        os_putc('0');
        return;
    }
    while (v > 0) {
        buf[i++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (i > 0) os_putc(buf[--i]);
}

static void print_hex16(uint16_t v) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[5];
    buf[0] = hex[(v >> 12) & 0xF];
    buf[1] = hex[(v >> 8) & 0xF];
    buf[2] = hex[(v >> 4) & 0xF];
    buf[3] = hex[v & 0xF];
    buf[4] = '\0';
    os_puts(buf);
}

static int has_gp_flag(const char *s) {
    int i = 0;
    while (s[i]) {
        if ((s[i] == '/' || s[i] == '-') &&
            (s[i+1] == 'g' || s[i+1] == 'G') &&
            (s[i+2] == 'p' || s[i+2] == 'P')) {
            return 1;
        }
        i++;
    }
    return 0;
}

int app_main(void) {
    hobx_info_t info, info2;
    uint16_t cs_val;
    uint16_t alloc_count = 0;
    uint16_t i, ok = 1;
    uint16_t bda_sel;

    os_puts("=== HOBX 286 Protected-Mode Test Suite ===\r\n");

    /* 1. Verify Ring 3 execution */
    cs_val = hobx_get_cs();
    os_puts("[1] Ring check: CS=0x");
    print_hex16(cs_val);
    os_puts(" (CPL=");
    print_u16(cs_val & 3);
    os_puts(") -> ");
    if ((cs_val & 3) == 3) {
        os_puts("PASS (Ring 3)\r\n");
    } else {
        os_puts("FAIL\r\n");
        return 1;
    }

    /* 2. Query HOBX info */
    hobx_get_info(&info);
    os_puts("[2] HOBX v");
    print_u16(info.version >> 8);
    os_putc('.');
    print_u16(info.version & 0xFF);
    os_puts(" | CPU: ");
    os_puts(os_cpu_name(info.cpu_type));
    os_puts(" | ExtRAM: ");
    print_u16(info.free_kb);
    os_putc('/');
    print_u16(info.total_kb);
    os_puts(" KB\r\n");

    /* Optional /gp fault test */
    s_args[0] = '\0';
    hobx_get_args(s_args, sizeof(s_args));
    if (has_gp_flag(s_args)) {
        uint8_t __far *bad = (uint8_t __far *)MK_FP(0x0008, 0x0000); /* Ring 0 GDT CS! */
        os_puts("[!] Triggering intentional #GP (Ring 3 accessing Ring 0 selector 0x0008)...\r\n");
        *bad = 0x42;
        os_puts("FAIL: #GP did not fire!\r\n");
        return 1;
    }

    /* 3. Allocate >1 MB (up to 20 x 64 KB = 1,280 KB) in extended RAM */
    os_puts("[3] Extended RAM test: allocating ");
    for (i = 0; i < TEST_SEG_COUNT; i++) {
        s_sels[i] = hobx_alloc_seg(0); /* 0 => full 64 KB */
        if (s_sels[i] == 0) break;
        alloc_count++;
    }
    print_u16(alloc_count);
    os_puts(" x 64 KB (");
    print_u16((uint16_t)(alloc_count * 64));
    os_puts(" KB)... ");

    if (alloc_count < 17) { /* > 1 MB requires at least 17 x 64 KB = 1088 KB */
        os_puts("FAIL (allocated < 1 MB)\r\n");
        ok = 0;
    } else {
        /* Write unique pattern at start, mid, and end of every 64 KB segment */
        for (i = 0; i < alloc_count; i++) {
            uint16_t __far *p = (uint16_t __far *)MK_FP(s_sels[i], 0);
            p[0]     = (uint16_t)(0xA000 + i);
            p[16384] = (uint16_t)(0xB000 + i);
            p[32767] = (uint16_t)(0xC000 + i);
        }
        /* Verify all patterns remain intact across all segments */
        for (i = 0; i < alloc_count; i++) {
            uint16_t __far *p = (uint16_t __far *)MK_FP(s_sels[i], 0);
            if (p[0]     != (uint16_t)(0xA000 + i) ||
                p[16384] != (uint16_t)(0xB000 + i) ||
                p[32767] != (uint16_t)(0xC000 + i)) {
                ok = 0;
                break;
            }
        }
        os_puts(ok ? "PASS\r\n" : "FAIL (data mismatch)\r\n");
    }

    /* Free all extended RAM segments and verify reclamation */
    for (i = 0; i < alloc_count; i++) {
        hobx_free_seg(s_sels[i]);
    }
    hobx_get_info(&info2);
    os_puts("[4] Free & reclaim check: ");
    print_u16(info2.free_kb);
    os_puts(" KB free -> ");
    if (info2.free_kb == info.free_kb) {
        os_puts("PASS\r\n");
    } else {
        os_puts("FAIL\r\n");
        ok = 0;
    }

    /* 5. BDA hardware selector check */
    bda_sel = hobx_hw_sel(HOBX_HW_BDA);
    os_puts("[5] BDA selector 0x");
    print_hex16(bda_sel);
    if (bda_sel != 0) {
        uint16_t __far *bda = (uint16_t __far *)MK_FP(bda_sel, 0x006C);
        uint16_t ticks = *bda;
        os_puts(" tick=0x");
        print_hex16(ticks);
        os_puts(" -> PASS\r\n");
    } else {
        os_puts(" -> FAIL\r\n");
        ok = 0;
    }

    /* 6. INT 0x21 File I/O reflection check */
    {
        static const char msg[] = "HOBX Ring 3 File Reflection OK!";
        char rbuf[48];
        uint16_t rd;
        int f_ok = 1;

        os_puts("[6] INT 0x21 file I/O reflection -> ");
        if (os_file_write("/PMTEST.TMP", msg, sizeof(msg) - 1) != 0) {
            f_ok = 0;
        } else {
            rd = os_file_read("/PMTEST.TMP", rbuf, sizeof(rbuf) - 1);
            if (rd != sizeof(msg) - 1) {
                f_ok = 0;
            } else {
                for (i = 0; i < rd; i++) {
                    if (rbuf[i] != msg[i]) { f_ok = 0; break; }
                }
            }
            os_file_delete("/PMTEST.TMP");
        }
        if (f_ok) {
            os_puts("PASS\r\n");
        } else {
            os_puts("FAIL\r\n");
            ok = 0;
        }
    }

    if (ok) {
        os_puts("PMTEST: ALL 6 TESTS PASSED!\r\n");
        return 0;
    }
    os_puts("PMTEST: SOME TESTS FAILED!\r\n");
    return 1;
}
