/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Native __far pointer test suite for hobbyOS CC.EXE.
 */

#include <hobbyos.h>

typedef struct {
    char     name[8];
    uint16_t val16;
    uint32_t val32;
} far_rec_t;

static uint8_t __far *make_far_ptr(uint16_t seg, uint16_t off) {
    return (uint8_t __far *)MK_FP(seg, off);
}

static uint16_t sum_far_bytes(const uint8_t __far *p, uint16_t n) {
    uint16_t s = 0, i;
    for (i = 0; i < n; i++) s += p[i];
    return s;
}

static int fail(const char *msg) {
    os_puts("FARTEST FAIL: ");
    os_puts(msg);
    os_putc('\n');
    return 1;
}

int main(void) {
    uint16_t seg;
    uint8_t __far *bp;
    uint16_t __far *wp;
    far_rec_t __far *rp;
    uint8_t near_arr[4];
    int i;

    if (sizeof(uint8_t __far *) != 4) return fail("sizeof far* != 4");
    if (sizeof(uint8_t *) != 2)       return fail("sizeof near* != 2");

    seg = os_mem_alloc(64); /* 1 KB far MCB segment */
    if (!seg) return fail("os_mem_alloc");

    /* Test 1: Byte far pointer indexing & ++ */
    bp = make_far_ptr(seg, 0);
    for (i = 0; i < 16; i++) bp[i] = (uint8_t)(i + 1);
    if (sum_far_bytes(bp, 16) != 136u) return fail("sum_far_bytes");
    bp += 4;
    if (*bp != 5) return fail("bp += 4");
    if (*bp++ != 5 || *bp != 6) return fail("bp++");

    /* Test 2: Near-to-far implicit promotion */
    near_arr[0] = 10; near_arr[1] = 20; near_arr[2] = 30; near_arr[3] = 40;
    if (sum_far_bytes(near_arr, 4) != 100u) return fail("near->far promote");

    /* Test 3: 16-bit word far pointer */
    wp = (uint16_t __far *)MK_FP(seg, 64);
    wp[0] = 0x1234u;
    wp[1] = 0xABCDu;
    if (wp[0] != 0x1234u || wp[1] != 0xABCDu) return fail("far uint16");

    /* Test 4: Far struct pointer ->field, [i].field, [i].name[k], 32-bit field */
    rp = (far_rec_t __far *)MK_FP(seg, 128);
    rp[0].name[0] = 'O'; rp[0].name[1] = 'K'; rp[0].name[2] = '\0';
    rp[0].val16 = 42u;
    rp[0].val32 = 123456ul;
    rp[1].val16 = 99u;
    rp[1].val32 = 70000ul;
    if (rp->val16 != 42u || rp->val32 != 123456ul) return fail("far struct 0");
    if (rp[1].val16 != 99u || rp[1].val32 != 70000ul) return fail("far struct 1");
    if (rp[0].name[0] != 'O' || rp[0].name[1] != 'K') return fail("far struct array");

    /* Test 5: Direct far MCB file I/O (write from far seg, read back to offset 256) */
    os_file_delete("/FARTMP.DAT");
    if (os_file_write("/FARTMP.DAT", (const void __far *)MK_FP(seg, 0), 16) != 16u) {
        return fail("os_file_write far");
    }
    if (os_file_read_offset("/FARTMP.DAT", MK_FP(seg, 256), 16, 0) != 16) {
        return fail("os_file_read_offset far");
    }
    if (sum_far_bytes((const uint8_t __far *)MK_FP(seg, 256), 16) != 136u) {
        return fail("far file round-trip");
    }
    os_file_delete("/FARTMP.DAT");

    os_mem_free(seg);
    os_puts("FARTEST: ALL 5 __FAR TESTS PASSED!\n");
    return 0;
}
