/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - CP/M 2.2 BDOS FCB File I/O HAL (libc/cpm_file.c).
 */

#include "inc/sys_hal.h"
#include "inc/string.h"
#include "inc/stdio.h"

extern uint16_t cpm_bdos(int fn, uint16_t de);

#define CPM_MAX_FDS 4

typedef struct {
    uint8_t  used;
    uint8_t  dirty;
    int      flags;
    uint32_t pos;
    uint32_t size;
    int16_t  rec_no;
    uint8_t  fcb[36];
    uint8_t  rec[128];
} cpm_fd_t;

static cpm_fd_t s_cfds[CPM_MAX_FDS];

static char up_ch(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

static void fill_fcb(uint8_t *fcb, const char *path) {
    int i;
    const char *p = path;

    memset(fcb, 0, 36u);
    memset(fcb + 1, ' ', 11u);

    /* Skip leading slash/backslash so "/FILE.TXT" maps cleanly to CP/M 8.3 */
    while (*p == '/' || *p == '\\') p++;

    /* Optional drive prefix (A:..P:) */
    if (p[0] && p[1] == ':') {
        char d = up_ch(p[0]);
        if (d >= 'A' && d <= 'P') fcb[0] = (uint8_t)(d - 'A' + 1);
        p += 2;
        while (*p == '/' || *p == '\\') p++;
    }

    i = 0;
    while (*p && *p != '.' && *p != '/' && *p != '\\') {
        if (i < 8) fcb[1 + i++] = (uint8_t)up_ch(*p);
        p++;
    }
    if (*p == '.') {
        p++;
        i = 0;
        while (*p && *p != '/' && *p != '\\') {
            if (i < 3) fcb[9 + i++] = (uint8_t)up_ch(*p);
            p++;
        }
    }
}

static void set_fcb_rec(uint8_t *fcb, uint16_t rno) {
    fcb[33] = (uint8_t)(rno & 0xFFu);
    fcb[34] = (uint8_t)(rno >> 8);
    fcb[35] = 0;
}

static int flush_rec(cpm_fd_t *f) {
    if (!f->dirty || f->rec_no < 0) return 0;
    set_fcb_rec(f->fcb, (uint16_t)f->rec_no);
    cpm_bdos(26, (uint16_t)f->rec);
    if (cpm_bdos(34, (uint16_t)f->fcb) != 0u) return -1;
    f->dirty = 0;
    return 0;
}

static int load_rec(cpm_fd_t *f, uint16_t rno, int for_write) {
    if (f->rec_no == (int16_t)rno) return 0;
    if (flush_rec(f) < 0) return -1;

    set_fcb_rec(f->fcb, rno);
    cpm_bdos(26, (uint16_t)f->rec);
    if (cpm_bdos(33, (uint16_t)f->fcb) != 0u) {
        if (!for_write) return -1;
        memset(f->rec, 0x1A, 128u);
    }
    f->rec_no = (int16_t)rno;
    return 0;
}

int __sys_open(const char *path, int flags) {
    int i;
    cpm_fd_t *f;

    for (i = 0; i < CPM_MAX_FDS; i++) {
        if (!s_cfds[i].used) break;
    }
    if (i >= CPM_MAX_FDS) return -1;

    f = &s_cfds[i];
    fill_fcb(f->fcb, path);
    f->rec_no = -1;
    f->dirty  = 0;

    if (flags & SYS_O_TRUNC) {
        cpm_bdos(19, (uint16_t)f->fcb); /* Delete existing */
        if (cpm_bdos(22, (uint16_t)f->fcb) == 0xFFu) return -1;
        f->size = 0UL;
    } else {
        if (cpm_bdos(15, (uint16_t)f->fcb) == 0xFFu) {
            if (!(flags & SYS_O_CREAT)) return -1;
            if (cpm_bdos(22, (uint16_t)f->fcb) == 0xFFu) return -1;
            f->size = 0UL;
        } else {
            uint16_t recs;
            cpm_bdos(35, (uint16_t)f->fcb); /* Compute file size */
            recs = (uint16_t)((uint16_t)f->fcb[33] | ((uint16_t)f->fcb[34] << 8));
            f->size = (uint32_t)recs << 7;
            /* Trim trailing CP/M 0x1A (^Z) padding in final record */
            if (recs > 0u && load_rec(f, (uint16_t)(recs - 1u), 0) == 0) {
                int k = 127;
                while (k >= 0 && f->rec[k] == 0x1Au) k--;
                f->size = ((uint32_t)(recs - 1u) << 7) + (uint32_t)(k + 1);
            }
        }
    }

    f->used  = 1;
    f->flags = flags;
    f->pos   = (flags & SYS_O_APPEND) ? f->size : 0UL;
    return i;
}

int __sys_close(int fd) {
    cpm_fd_t *f;
    if (fd < 0 || fd >= CPM_MAX_FDS || !s_cfds[fd].used) return -1;
    f = &s_cfds[fd];
    flush_rec(f);
    cpm_bdos(16, (uint16_t)f->fcb);
    f->used = 0;
    return 0;
}

int __sys_read(int fd, void *buf, uint16_t count) {
    cpm_fd_t *f;
    uint8_t *dst = (uint8_t *)buf;
    uint16_t got = 0;

    if (fd < 0 || fd >= CPM_MAX_FDS || !s_cfds[fd].used) return -1;
    f = &s_cfds[fd];
    while (got < count && f->pos < f->size) {
        uint16_t rno  = (uint16_t)(f->pos >> 7);
        uint16_t roff = (uint16_t)(f->pos & 127UL);
        uint16_t avail = (uint16_t)(128u - roff);
        uint32_t rem   = f->size - f->pos;
        uint16_t chunk = (uint16_t)(count - got);
        if (chunk > avail) chunk = avail;
        if ((uint32_t)chunk > rem) chunk = (uint16_t)rem;
        if (load_rec(f, rno, 0) < 0) break;
        memcpy(dst + got, f->rec + roff, chunk);
        got    = (uint16_t)(got + chunk);
        f->pos += (uint32_t)chunk;
    }
    return (int)got;
}

int __sys_write(int fd, const void *buf, uint16_t count) {
    cpm_fd_t *f;
    const uint8_t *src = (const uint8_t *)buf;
    uint16_t put = 0;

    if (fd < 0 || fd >= CPM_MAX_FDS || !s_cfds[fd].used) return -1;
    f = &s_cfds[fd];
    while (put < count) {
        uint16_t rno   = (uint16_t)(f->pos >> 7);
        uint16_t roff  = (uint16_t)(f->pos & 127UL);
        uint16_t avail = (uint16_t)(128u - roff);
        uint16_t chunk = (uint16_t)(count - put);
        if (chunk > avail) chunk = avail;
        if (load_rec(f, rno, 1) < 0) return -1;
        memcpy(f->rec + roff, src + put, chunk);
        f->dirty = 1;
        put    = (uint16_t)(put + chunk);
        f->pos += (uint32_t)chunk;
        if (f->pos > f->size) f->size = f->pos;
    }
    return (int)put;
}

int32_t __sys_seek(int fd, int32_t offset, int whence) {
    cpm_fd_t *f;
    int32_t npos;
    if (fd < 0 || fd >= CPM_MAX_FDS || !s_cfds[fd].used) return -1L;
    f = &s_cfds[fd];
    if (whence == SEEK_SET)      npos = offset;
    else if (whence == SEEK_CUR) npos = (int32_t)f->pos + offset;
    else if (whence == SEEK_END) npos = (int32_t)f->size + offset;
    else return -1L;
    if (npos < 0L) npos = 0L;
    f->pos = (uint32_t)npos;
    return npos;
}

int __sys_remove(const char *path) {
    uint8_t fcb[36];
    fill_fcb(fcb, path);
    return (cpm_bdos(19, (uint16_t)fcb) != 0xFFu) ? 0 : -1;
}

int __sys_rename(const char *oldpath, const char *newpath) {
    uint8_t fcb[36];
    uint8_t nfcb[36];
    fill_fcb(fcb, oldpath);
    fill_fcb(nfcb, newpath);
    memcpy(fcb + 16, nfcb, 16u);
    return (cpm_bdos(23, (uint16_t)fcb) != 0xFFu) ? 0 : -1;
}
