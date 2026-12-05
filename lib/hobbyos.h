/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Native hobbyOS C Header (/INC/HOBBYOS.H) for CC.EXE + LIBOS.O.
 */

#ifndef HOBBYOS_NATIVE_H
#define HOBBYOS_NATIVE_H

typedef unsigned char  uint8_t;
typedef signed char    int8_t;
typedef unsigned int   uint16_t;
typedef int            int16_t;
typedef unsigned long  uint32_t;
typedef long           int32_t;
typedef unsigned int   size_t;

#define NULL 0

/* Console & Process */
extern void os_exit(int code);
extern void os_putc(char c);
extern void os_puts(char *s);
extern int  os_getc(void);
extern int  os_kbhit(void);
extern void os_cls(void);
extern void os_set_cursor(int row, int col);
extern char *os_get_args(void);
extern int  os_cpu_type(void);
extern int  os_video_type(void);
extern int  os_exec(char *filename, char *args);

/* Memory & Far Segment Helpers */
extern uint16_t os_mem_alloc(uint16_t paras);
extern void     os_mem_free(uint16_t seg);
extern uint16_t os_mem_avail(void);
extern uint8_t  far_peek8(uint16_t seg, uint16_t off);
extern void     far_poke8(uint16_t seg, uint16_t off, uint8_t val);
extern uint16_t far_peek16(uint16_t seg, uint16_t off);
extern void     far_poke16(uint16_t seg, uint16_t off, uint16_t val);
extern void     far_copy_in(void *dst, uint16_t src_seg, uint16_t src_off, uint16_t len);
extern void     far_copy_out(uint16_t dst_seg, uint16_t dst_off, void *src, uint16_t len);

/* Filesystem */
extern int      os_file_delete(char *path);
extern long     os_file_size(char *path);
extern uint16_t os_file_read(char *path, void *buf, uint16_t max_len);
extern uint16_t os_file_write(char *path, void *buf, uint16_t len);
extern uint16_t os_file_read_offset(char *path, void *buf, uint16_t max_len, uint32_t offset);
extern uint16_t os_file_write_offset(char *path, void *buf, uint16_t len, uint32_t offset);
extern int      os_mkdir(char *path);
extern int os_rmdir(char *path);
extern int os_chdir(char *path);
extern int os_getcwd(char *buf, uint16_t max_len);

/* Graphics & Sound */
extern int  os_gfx_set_mode(int mode);
extern void os_gfx_clear(int color);
extern void os_gfx_putpixel(int x, int y, int color);
extern void os_gfx_vsync(void);
extern void os_sound_tone(uint16_t freq_hz);
extern void os_sound_stop(void);

/* Formatting & String Utilities */
extern void os_print_uint(uint16_t v);
extern void os_print_int(int v);
extern void os_print_ulong(uint32_t v);
extern void os_print_long(int32_t v);
extern uint16_t strlen(char *s);
extern int      strcmp(char *a, char *b);
extern char    *strcpy(char *dst, char *src);
extern void    *memset(void *dst, int val, uint16_t n);
extern void    *memcpy(void *dst, void *src, uint16_t n);

#endif
