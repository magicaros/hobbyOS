/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - FAT16 File I/O HAL (libc/sys_file.c).
 */

#include "inc/sys_hal.h"
#include "inc/string.h"
#include "inc/stdio.h"
#include "../lib/hobbyos.h"

#define HAL_MAX_FDS 8

typedef struct {
    uint8_t  used;
    uint8_t  started;
    int      flags;
    uint32_t pos;
    uint32_t size;
    char     path[64];
} hal_fd_t;

static hal_fd_t s_fds[HAL_MAX_FDS];

int __sys_open(const char *path, int flags) {
    int i;
    long fsz;

    for (i = 0; i < HAL_MAX_FDS; i++) {
        if (!s_fds[i].used) break;
    }
    if (i >= HAL_MAX_FDS) return -1;

    fsz = os_file_size(path);
    if (fsz < 0L) {
        if (!(flags & SYS_O_CREAT)) return -1;
        s_fds[i].size = 0UL;
        s_fds[i].started = 0;
    } else {
        if (flags & SYS_O_TRUNC) {
            os_file_delete(path);
            s_fds[i].size = 0UL;
            s_fds[i].started = 0;
        } else {
            s_fds[i].size = (uint32_t)fsz;
            s_fds[i].started = 1;
        }
    }

    s_fds[i].used  = 1;
    s_fds[i].flags = flags;
    s_fds[i].pos   = (flags & SYS_O_APPEND) ? s_fds[i].size : 0UL;
    strncpy(s_fds[i].path, path, 63u);
    s_fds[i].path[63] = '\0';
    return i;
}

int __sys_close(int fd) {
    if (fd < 0 || fd >= HAL_MAX_FDS || !s_fds[fd].used) return -1;
    if ((s_fds[fd].flags & SYS_O_CREAT) && !s_fds[fd].started) {
        uint8_t dummy = 0;
        os_file_write(s_fds[fd].path, (const void __far *)&dummy, 0u);
    }
    s_fds[fd].used = 0;
    return 0;
}

int __sys_read(int fd, void *buf, uint16_t count) {
    uint32_t rem;
    uint16_t want, got;

    if (fd < 0 || fd >= HAL_MAX_FDS || !s_fds[fd].used) return -1;
    if (s_fds[fd].pos >= s_fds[fd].size) return 0;
    rem = s_fds[fd].size - s_fds[fd].pos;
    want = ((uint32_t)count > rem) ? (uint16_t)rem : count;
    if (want == 0u) return 0;

    got = os_file_read_offset(s_fds[fd].path, (void __far *)buf, want, s_fds[fd].pos);
    if (got == 0xFFFFu) return -1;
    s_fds[fd].pos += (uint32_t)got;
    return (int)got;
}

int __sys_write(int fd, const void *buf, uint16_t count) {
    uint16_t wr;
    if (fd < 0 || fd >= HAL_MAX_FDS || !s_fds[fd].used) return -1;
    if (count == 0u) return 0;

    if (!s_fds[fd].started && s_fds[fd].pos == 0UL) {
        wr = os_file_write(s_fds[fd].path, (const void __far *)buf, count);
        if (wr == 0xFFFFu) return -1;
        s_fds[fd].started = 1;
    } else {
        wr = os_file_write_offset(s_fds[fd].path, (const void __far *)buf, count, s_fds[fd].pos);
        if (wr == 0xFFFFu) return -1;
        s_fds[fd].started = 1;
    }
    s_fds[fd].pos += (uint32_t)wr;
    if (s_fds[fd].pos > s_fds[fd].size) s_fds[fd].size = s_fds[fd].pos;
    return (int)wr;
}

int32_t __sys_seek(int fd, int32_t offset, int whence) {
    int32_t npos;
    if (fd < 0 || fd >= HAL_MAX_FDS || !s_fds[fd].used) return -1L;
    if (whence == SEEK_SET)      npos = offset;
    else if (whence == SEEK_CUR) npos = (int32_t)s_fds[fd].pos + offset;
    else if (whence == SEEK_END) npos = (int32_t)s_fds[fd].size + offset;
    else return -1L;
    if (npos < 0L) npos = 0L;
    s_fds[fd].pos = (uint32_t)npos;
    return npos;
}

int __sys_remove(const char *path) {
    return (os_file_delete(path) == 0) ? 0 : -1;
}

int __sys_rename(const char *oldpath, const char *newpath) {
    (void)oldpath; (void)newpath;
    return -1;
}
