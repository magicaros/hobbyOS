/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Host build shim for running ASM.EXE natively on Linux during `make`
 * to pre-assemble HOBO v1 runtime objects (/LIB/CRT0.O, /LIB/LIBOS.O).
 */
#ifndef HOBBYOS_H
#define HOBBYOS_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define __far
#define MK_FP(seg, off) (s_host_segs[(seg)])

static void *s_host_segs[256];

static inline uint16_t os_mem_alloc(uint16_t paras) {
    int i;
    for (i = 1; i < 256; i++) {
        if (!s_host_segs[i]) {
            s_host_segs[i] = calloc(1, (size_t)paras * 16 + 16);
            return (uint16_t)i;
        }
    }
    return 0;
}
static inline void os_mem_free(uint16_t seg) {
    if (seg > 0 && seg < 256 && s_host_segs[seg]) {
        free(s_host_segs[seg]);
        s_host_segs[seg] = NULL;
    }
}
static inline void os_putc(char c) { putchar(c); }
static inline void os_puts(const char *s) { fputs(s, stdout); }

extern const char *g_host_args;
static inline const char *os_get_args(void) { return g_host_args; }

static inline long os_file_size(const char *path) {
    FILE *f = fopen(path, "rb");
    long sz;
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fclose(f);
    return sz;
}
static inline uint16_t os_file_read_offset(const char *path, void *buf, uint16_t len, uint32_t off) {
    FILE *f = fopen(path, "rb");
    size_t n;
    if (!f) return 0xFFFF;
    fseek(f, (long)off, SEEK_SET);
    n = fread(buf, 1, len, f);
    fclose(f);
    return (uint16_t)n;
}
static inline int os_file_delete(const char *path) { remove(path); return 0; }
static inline uint16_t os_file_write(const char *path, const void *buf, uint16_t len) {
    FILE *f = fopen(path, "wb");
    size_t n;
    if (!f) return 0xFFFF;
    n = fwrite(buf, 1, len, f);
    fclose(f);
    return (uint16_t)n;
}
static inline uint16_t os_file_write_offset(const char *path, const void *buf, uint16_t len, uint32_t off) {
    FILE *f = fopen(path, "r+b");
    size_t n;
    if (!f) return 0xFFFF;
    fseek(f, (long)off, SEEK_SET);
    n = fwrite(buf, 1, len, f);
    fclose(f);
    return (uint16_t)n;
}

static inline int os_exec(const char *f, const char *a) { (void)f; (void)a; return 0; }

#endif
