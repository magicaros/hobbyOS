/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS GEOS-Inspired Desktop Environment — Shared Toolkit Header.
 * Provides a 640x200 1-bit logical framebuffer (1:1 on CGA Mode 0x06,
 * 2x pixel height centered on VGA Mode 0x12), dirty-rectangle blitting,
 * RecoverRectangle save-under, proportional bitmap font rendering,
 * declarative menus/dialogs/icons, VLIR containers, Scrap exchange,
 * and Swap-on-Demand Desk Accessories.
 */

#ifndef HOBBYOS_GEOS_H
#define HOBBYOS_GEOS_H

#include "hobbyos.h"

/* Logical 1-bit canvas geometry (16,000 bytes = 1,000 paragraphs) */
#define GEOS_W          640
#define GEOS_H          200
#define GEOS_STRIDE     80
#define GEOS_FB_BYTES   16000
#define GEOS_FB_PARAS   1000

/* Fill patterns (classic 8-bit GEOS style) */
#define PAT_BLACK       0
#define PAT_WHITE       1
#define PAT_GRAY50      2   /* 50% checkerboard desktop stipple */
#define PAT_GRAY25      3   /* 25% light stipple */
#define PAT_GRAY75      4   /* 75% dark stipple */
#define PAT_HSTRIPE     5   /* Horizontal stripes */
#define PAT_DIAG        6   /* Diagonal hatch */

/* Bitmap blit modes */
#define BLIT_COPY       0
#define BLIT_OR         1
#define BLIT_XOR        2
#define BLIT_INV        3

/* Video backend active */
#define GEOS_VID_NONE   0
#define GEOS_VID_CGA    1   /* Mode 0x06 (640x200 1-bit, 0xB800 interleaved) */
#define GEOS_VID_VGA    2   /* Mode 0x12 (640x480 planar, 2x height @ y+40) */

/* Icon dimensions (classic GEOS 24x21 = 3 bytes * 21 rows = 63 bytes) */
#define GEOS_ICON_W     24
#define GEOS_ICON_H     21
#define GEOS_ICON_BYTES 63

/* Standard built-in icon IDs */
#define ICON_FILE       0
#define ICON_FOLDER     1
#define ICON_APP        2
#define ICON_CPM        3
#define ICON_BASIC      4
#define ICON_TEXT       5
#define ICON_SOURCE     6
#define ICON_VLIR       7
#define ICON_MUSIC      8
#define ICON_PIC        9
#define ICON_DRIVE      10
#define ICON_TRASH      11
#define ICON_DA         12
#define ICON_COUNT      13

/* Keyboard special codes (match kernel/kbd.c) */
#define KEY_CTRL_A      0x0001
#define KEY_CTRL_C      0x0003
#define KEY_CTRL_V      0x0016
#define KEY_CTRL_X      0x0018
#define KEY_ESC         0x001B
#define KEY_ENTER       0x000D
#define KEY_BACKSPACE   0x0008
#define KEY_TAB         0x0009
#define KEY_UP          0x4800
#define KEY_DOWN        0x5000
#define KEY_LEFT        0x4B00
#define KEY_RIGHT       0x4D00
#define KEY_PGUP        0x4900
#define KEY_PGDN        0x5100
#define KEY_HOME        0x4700
#define KEY_END         0x4F00
#define KEY_DEL         0x5300
#define KEY_F1          0x3B00
#define KEY_F2          0x3C00
#define KEY_F3          0x3D00
#define KEY_F4          0x3E00
#define KEY_F5          0x3F00
#define KEY_F9          0x4300
#define KEY_F10         0x4400

/* Rectangle */
typedef struct {
    int16_t x;
    int16_t y;
    int16_t w;
    int16_t h;
} geos_rect_t;

/* Mouse + input state */
typedef struct {
    int16_t  x;
    int16_t  y;
    uint8_t  buttons;      /* bit 0 = left, bit 1 = right */
    uint8_t  prev_buttons;
    uint8_t  has_hw_mouse;
    uint8_t  emu_mouse;    /* 1 = Ctrl+M keyboard mouse emulation active */
    uint8_t  cursor_shown;
    int16_t  cursor_x;
    int16_t  cursor_y;
} geos_input_t;

/* =========================================================================
 * VLIR (Variable Length Index Record) Container Format
 * ========================================================================= */
#define VLIR_MAGIC_0    'V'
#define VLIR_MAGIC_1    'L'
#define VLIR_MAGIC_2    'I'
#define VLIR_MAGIC_3    'R'
#define VLIR_VERSION    1
#define VLIR_MAX_RECS   127
#define VLIR_HDR_SIZE   1024

#define VLIR_TYPE_DOC   1
#define VLIR_TYPE_NOTE  2
#define VLIR_TYPE_APP   3
#define VLIR_TYPE_DA    4
#define VLIR_TYPE_SCRAP 5

#pragma pack(push, 1)
typedef struct {
    uint32_t offset;       /* Byte offset in file (0 = empty record) */
    uint16_t length;       /* Record length in bytes (0 = empty) */
} vlir_rec_entry_t;

typedef struct {
    char             magic[4];              /* "VLIR" */
    uint8_t          version;               /* VLIR_VERSION (1) */
    uint8_t          file_type;             /* VLIR_TYPE_* */
    uint16_t         rec_count;             /* Highest active record + 1 */
    char             author[16];            /* Null-terminated author */
    char             info[32];              /* Null-terminated description */
    uint8_t          icon[GEOS_ICON_BYTES]; /* Embedded 24x21 1-bit icon */
    vlir_rec_entry_t recs[VLIR_MAX_RECS];   /* 127 * 6 = 762 bytes */
    uint8_t          pad[VLIR_HDR_SIZE - (4 + 1 + 1 + 2 + 16 + 32 + 63 + 762)];
} vlir_header_t;
#pragma pack(pop)

/* =========================================================================
 * Declarative Menu Definitions (DoMenu)
 * ========================================================================= */
#define GEOS_MENU_BAR_H     14
#define GEOS_MAX_MENUS      8
#define GEOS_MAX_MENU_ITEMS 12

typedef struct {
    const char *label;      /* NULL = horizontal separator line */
    uint16_t    cmd_id;     /* Returned command ID when selected */
    uint8_t     enabled;    /* 1 = active, 0 = disabled */
} geos_menu_item_t;

typedef struct {
    const char             *title;
    int16_t                 x;      /* Computed by geos_menu_layout() */
    int16_t                 w;      /* Computed by geos_menu_layout() */
    uint8_t                 count;
    const geos_menu_item_t *items;
} geos_menu_t;

/* =========================================================================
 * Graphics Engine (user/geos_gfx.c)
 * ========================================================================= */
extern geos_input_t g_input;
extern uint8_t      g_video_mode;

int  geos_gfx_init(uint8_t force_cga);
void geos_gfx_shutdown(void);
int  geos_gfx_reenter(void);

uint8_t __far *geos_fb_ptr(void);
uint8_t __far *geos_bg_ptr(void);

/* Dirty rectangle management & blitting */
void geos_dirty_reset(void);
void geos_dirty_add(int16_t x, int16_t y, int16_t w, int16_t h);
void geos_dirty_all(void);
void geos_flush(void);

/* Background save-under / RecoverRectangle */
void geos_bg_capture_all(void);
void geos_bg_save_rect(int16_t x, int16_t y, int16_t w, int16_t h);
void geos_recover_rect(int16_t x, int16_t y, int16_t w, int16_t h);

/* Drawing primitives (operate on logical 640x200 framebuffer) */
void    geos_putpixel(int16_t x, int16_t y, uint8_t val);
uint8_t geos_getpixel(int16_t x, int16_t y);
void    geos_hline(int16_t x, int16_t y, int16_t w, uint8_t val);
void    geos_vline(int16_t x, int16_t y, int16_t h, uint8_t val);
void    geos_line(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t val);
void geos_rect_fill(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t pat);
void geos_rect_frame(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t val);
void geos_rect_invert(int16_t x, int16_t y, int16_t w, int16_t h);
void geos_rect_shadow(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t fill_pat);
void geos_blit_bitmap(int16_t x, int16_t y, int16_t w, int16_t h,
                      const uint8_t *bits, uint8_t mode);

/* Proportional BSW-style bitmap font (9px line height) */
#define GEOS_FONT_H 9
int16_t geos_char_width(char c);
int16_t geos_text_width(const char *s);
void    geos_draw_text(int16_t x, int16_t y, const char *s, uint8_t invert);
void    geos_draw_text_clip(int16_t x, int16_t y, int16_t max_w,
                            const char *s, uint8_t invert);

/* Software mouse cursor & input polling */
void     geos_cursor_show(void);
void     geos_cursor_hide(void);
void     geos_cursor_move(int16_t nx, int16_t ny);
void     geos_cursor_set_icon(const uint8_t *icon24x21);
void     geos_input_poll(uint16_t *out_key, uint8_t *out_click, uint8_t *out_rclick);
uint32_t geos_get_ticks(void);

/* =========================================================================
 * VLIR, Scrap & Swap-on-Demand (user/geos_vlir.c)
 * ========================================================================= */
int  vlir_create(const char *path, uint8_t file_type, const char *author,
                 const char *info, const uint8_t *icon);
int  vlir_read_header(const char *path, vlir_header_t *hdr);
int  vlir_read_record(const char *path, uint8_t rec_idx, void __far *buf, uint16_t max_len);
int  vlir_write_record(const char *path, uint8_t rec_idx, const void __far *data, uint16_t len);

void geos_scrap_set_root(const char *geos_root);
void geos_scrap_get_dir(char *out_dir, uint16_t max_len);
int  geos_scrap_write_text(const char __far *text, uint16_t len);
int  geos_scrap_read_text(char __far *buf, uint16_t max_len);
int  geos_scrap_write_photo(uint16_t w, uint16_t h, const uint8_t __far *bits, uint16_t byte_len);
int  geos_scrap_read_photo(uint16_t *out_w, uint16_t *out_h, uint8_t __far *bits, uint16_t max_len);

/* Swap-on-Demand screen preservation for Desk Accessories (EMS -> XMS -> MCB -> Disk) */
typedef struct {
    uint8_t  mode;       /* 0=none, 1=EMS, 2=XMS, 3=MCB, 4=Disk */
    int16_t  ems_page;
    uint16_t xms_handle;
    uint16_t mcb_seg;
} geos_swap_t;

int  geos_swap_save(geos_swap_t *sw);
void geos_swap_restore(geos_swap_t *sw);

/* =========================================================================
 * UI Toolkit: Menus, Dialogs & Icons (user/geos_ui.c)
 * ========================================================================= */
const uint8_t *geos_get_icon(uint8_t icon_id);
uint8_t        geos_icon_for_file(const char *name, uint8_t attr);
void           geos_draw_icon(int16_t x, int16_t y, const uint8_t *bits,
                              const char *label, uint8_t selected);

void     geos_menu_layout(geos_menu_t *menus, uint8_t count);
void     geos_menu_draw_bar(const geos_menu_t *menus, uint8_t count, int8_t active_idx);
uint16_t geos_menu_track(const geos_menu_t *menus, uint8_t count, int8_t start_idx);

void geos_draw_button(int16_t x, int16_t y, int16_t w, int16_t h,
                      const char *label, uint8_t focused);
void geos_dlg_alert(const char *title, const char *line1, const char *line2);
int  geos_dlg_confirm(const char *title, const char *line1, const char *line2);
int  geos_dlg_input(const char *title, const char *prompt, char *buf, uint16_t max_len);

/* =========================================================================
 * Built-in Quick Text Viewer (Standalone DAs live in /GEOS/DA/*.DA)
 * ========================================================================= */
void geos_da_view_text(const char *path);

/* =========================================================================
 * Freestanding String / Memory Helpers (shared across modules)
 * ========================================================================= */
uint16_t g_strlen(const char *s);
void     g_strcpy(char *dst, const char *src);
void     g_strncpy(char *dst, const char *src, uint16_t max_len);
void     g_strcat(char *dst, const char *src);
int      g_strcmp(const char *a, const char *b);
int      g_stricmp(const char *a, const char *b);
void     g_memset(void *dst, uint8_t val, uint16_t len);
void     g_memcpy(void *dst, const void *src, uint16_t len);
void     g_fmemcpy(void __far *dst, const void __far *src, uint16_t len);
void     g_fmemset(void __far *dst, uint8_t val, uint16_t len);
void     g_u16_to_str(uint16_t val, char *out);
void     g_u32_to_str(uint32_t val, char *out);
void     g_i32_to_str(int32_t val, char *out);

#endif /* HOBBYOS_GEOS_H */
