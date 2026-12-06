/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Native hobbyOS C Header (/INC/HOBBYOS.H) for CC.EXE + LIBOS.O.
 */

#ifndef HOBBYOS_NATIVE_H
#define HOBBYOS_NATIVE_H

/* Watcom-to-native compatibility shims */
#define __far
#define __inline
#define MK_FP(seg, off) ((void *)(off))
#define app_main main

typedef unsigned char  uint8_t;
typedef signed char    int8_t;
typedef unsigned int   uint16_t;
typedef int            int16_t;
typedef unsigned long  uint32_t;
typedef long           int32_t;
typedef unsigned int   size_t;

#define NULL 0

/* CPU & Video Types */
#define CPU_TYPE_8088      0
#define CPU_TYPE_8086      1
#define CPU_TYPE_V20       2
#define CPU_TYPE_V30       3
#define CPU_TYPE_186       4
#define CPU_TYPE_286       5
#define CPU_TYPE_386       6

#define VIDEO_TYPE_UNKNOWN 0
#define VIDEO_TYPE_MDA     1
#define VIDEO_TYPE_CGA     2
#define VIDEO_TYPE_EGA     3
#define VIDEO_TYPE_VGA     4

/* Video Modes */
#define OS_MODE_TEXT_80x25      0x03
#define OS_MODE_CGA_320x200     0x04
#define OS_MODE_CGA_320x200_ALT 0x05
#define OS_MODE_CGA_640x200     0x06
#define OS_MODE_VGA_640x480     0x12
#define OS_MODE_VGA_320x200_256 0x13

/* Text Attributes */
#define ATTR_DEFAULT     0x07
#define ATTR_BRIGHT      0x0F
#define ATTR_GREEN       0x0A
#define ATTR_CYAN        0x0B
#define ATTR_YELLOW      0x0E
#define ATTR_RED         0x0C
#define ATTR_BANNER      0x1F

/* FAT Directory Attributes */
#define OS_ATTR_DIRECTORY 0x10
#define OS_ATTR_ARCHIVE   0x20

/* Break Modes */
#define BREAK_MODE_NORMAL 0
#define BREAK_MODE_RAW    1

/* Sound Constants */
#define SOUND_DEV_NONE       0
#define SOUND_DEV_SPEAKER    1
#define SOUND_DEV_OPL2       2
#define SOUND_DEV_OPL3       3

#define SOUND_VOL_MASTER     0
#define SOUND_VOL_FM         1
#define SOUND_VOL_PCM        2

#define SB_TYPE_NONE         0
#define SB_TYPE_SB10         1
#define SB_TYPE_SB20         2
#define SB_TYPE_PRO          3
#define SB_TYPE_16           4

/* Structs */
typedef struct {
    char     name[13];
    uint8_t  attr;
    uint32_t size;
} os_dir_entry_t;

typedef struct {
    char     name[8];
    uint8_t  normal[128];
    uint8_t  shift[128];
    uint8_t  altgr[128];
} os_keymap_t;

/* Console & Process */
extern void     os_exit(int code);
extern void     os_putc(char c);
extern void     os_puts(const char *s);
extern int      os_getc(void);
extern int      os_kbhit(void);
extern uint16_t os_keyb_getc_direct(void);
extern int      os_keyb_kbhit_direct(void);
extern void     os_cls(void);
extern void     os_set_cursor(int row, int col);
extern char    *os_get_args(void);
extern int      os_cpu_type(void);
extern int      os_video_type(void);
extern int      os_exec(const char *filename, const char *args);

/* Keyboard Layouts */
extern int os_keyb_set_map(const os_keymap_t *map);
extern int os_keyb_get_name(char *name_buf);
extern int os_keyb_state(uint8_t scancode);

/* Memory & Far Segment Helpers */
extern uint16_t get_ds(void);
extern uint16_t os_mem_alloc(uint16_t paras);
extern void     os_mem_free(uint16_t seg);
extern uint16_t os_mem_avail(void);
extern uint8_t  far_peek8(uint16_t seg, uint16_t off);
extern void     far_poke8(uint16_t seg, uint16_t off, uint8_t val);
extern uint16_t far_peek16(uint16_t seg, uint16_t off);
extern void     far_poke16(uint16_t seg, uint16_t off, uint16_t val);
extern void     far_copy_in(void *dst, uint16_t src_seg, uint16_t src_off, uint16_t len);
extern void     far_copy_out(uint16_t dst_seg, uint16_t dst_off, const void *src, uint16_t len);

/* Filesystem */
extern int      os_file_delete(const char *path);
extern long     os_file_size(const char *path);
extern uint16_t os_file_read(const char *path, void *buf, uint16_t max_len);
extern uint16_t os_file_write(const char *path, const void *buf, uint16_t len);
extern uint16_t os_file_read_offset(const char *path, void *buf, uint16_t max_len, uint32_t offset);
extern uint16_t os_file_write_offset(const char *path, const void *buf, uint16_t len, uint32_t offset);
extern int      os_dir_entry(uint16_t index, os_dir_entry_t *entry);
extern int      os_dir_entry_at(const char *path, uint16_t index, os_dir_entry_t *entry);
extern int      os_mkdir(const char *path);
extern int      os_rmdir(const char *path);
extern int      os_chdir(const char *path);
extern int      os_getcwd(char *buf, uint16_t max_len);

/* Graphics & Sound */
extern int     os_gfx_set_mode(int mode);
extern void    os_gfx_clear(int color);
extern void    os_gfx_putpixel(int x, int y, int color);
extern void    os_gfx_vsync(void);
extern void    os_sound_tone(uint16_t freq_hz);
extern void    os_sound_stop(void);
extern int16_t os_sound_get_vol(uint8_t channel);
extern int16_t os_sound_set_vol(uint8_t channel, uint8_t pct);
extern int     os_sound_info_ex(uint16_t *port, uint16_t *channels, uint8_t *sb_type, uint16_t *sb_base);

static const char *os_sound_sb_name(uint8_t sb_type) {
    switch (sb_type) {
    case SB_TYPE_16:   return "Sound Blaster 16 (CT1745 Mixer)";
    case SB_TYPE_PRO:  return "Sound Blaster Pro (CT1345 Mixer)";
    case SB_TYPE_SB20: return "Sound Blaster 2.0";
    case SB_TYPE_SB10: return "Sound Blaster 1.0/1.5";
    default:           return "None / Unsupported";
    }
}

/* Formatting & String Utilities */
extern void     os_print_uint(uint16_t v);
extern void     os_print_int(int v);
extern void     os_print_ulong(uint32_t v);
extern void     os_print_long(int32_t v);
extern uint16_t strlen(const char *s);
extern int      strcmp(const char *a, const char *b);
extern char    *strcpy(char *dst, const char *src);
extern void    *memset(void *dst, int val, uint16_t n);
extern void    *memcpy(void *dst, const void *src, uint16_t n);

#endif
