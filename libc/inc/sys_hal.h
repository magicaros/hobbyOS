/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - Platform HAL contract.
 * Implemented by libc/sys_hobbyos.c (8086 hobbyOS) and future libc/sys_cpm.c (8080 CP/M).
 */

#ifndef _LIBC_SYS_HAL_H
#define _LIBC_SYS_HAL_H

#include "stdint.h"
#include "stddef.h"

/* Process & Console */
void     __sys_exit(int code);
void     __sys_putc(int c);
int      __sys_getc(void);

/* Near heap bounds [out_base, out_limit) inside DGROUP/TPA */
void     __sys_heap_bounds(uint16_t *out_base, uint16_t *out_limit);

/* File I/O (stateless offset-based or FCB-backed behind handle 0..7) */
#define SYS_O_RDONLY 0x01
#define SYS_O_WRONLY 0x02
#define SYS_O_RDWR   0x03
#define SYS_O_CREAT  0x04
#define SYS_O_TRUNC  0x08
#define SYS_O_APPEND 0x10

int      __sys_open(const char *path, int flags);
int      __sys_close(int fd);
int      __sys_read(int fd, void *buf, uint16_t count);
int      __sys_write(int fd, const void *buf, uint16_t count);
int32_t  __sys_seek(int fd, int32_t offset, int whence);
int      __sys_remove(const char *path);
int      __sys_rename(const char *oldpath, const char *newpath);

#endif /* _LIBC_SYS_HAL_H */
