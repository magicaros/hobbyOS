/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS GEOS Resident API (INT 0x60) — Public ABI for Native .GEO Apps & DAs.
 * Calling INT 0x60 with AX=0x4745 ('GE') returns AX=0x4F53 ('OS') and
 * ES:BX pointing to a versioned const geos_api_t table in resident GEOS.EXE.
 */

#ifndef HOBBYOS_GEOS_API_H
#define HOBBYOS_GEOS_API_H

#include "geos.h"

#define GEOS_API_MAGIC_REQ  0x4745  /* 'GE' */
#define GEOS_API_MAGIC_ACK  0x4F53  /* 'OS' */
#define GEOS_API_VERSION    1

/* Extra VLIR file types for native GEOS apps */
#define VLIR_TYPE_PAINT     6
#define VLIR_TYPE_WRITE     7
#define VLIR_TYPE_CALC      8
#define VLIR_TYPE_CHART     9

/* Far menu descriptor for cross-segment DoMenu calls */
typedef struct {
    const char __far *label;    /* NULL = separator */
    uint16_t          cmd_id;
    uint8_t           enabled;
} geos_fmenu_item_t;

typedef struct {
    const char __far              *title;
    int16_t                        x;
    int16_t                        w;
    uint8_t                        count;
    const geos_fmenu_item_t __far *items;
} geos_fmenu_t;

/* Resident desktop session state preserved across app launches */
typedef struct {
    char     cwd[80];
    char     geos_root[40];     /* Dynamic GEOS root (e.g. "HD0A:/GEOS", "RAM:/GEOS") */
    char     selected_path[96]; /* Currently selected file path on deskTop (for DAs) */
    uint16_t page;
    uint8_t  view_mode;
    uint8_t  drive_page;
    uint8_t  valid;
} geos_session_t;

/* Versioned Resident GEOS Kernal API Table */
typedef struct {
    uint16_t version;
    uint16_t size;
    uint8_t  video_mode;
    uint8_t  has_hw_mouse;

    /* Framebuffer & dirty rectangles */
    uint8_t __far * (__far __cdecl *fb_ptr)(void);
    void (__far __cdecl *dirty_add)(int16_t x, int16_t y, int16_t w, int16_t h);
    void (__far __cdecl *dirty_all)(void);
    void (__far __cdecl *flush)(void);
    void (__far __cdecl *bg_capture_all)(void);
    void (__far __cdecl *bg_save_rect)(int16_t x, int16_t y, int16_t w, int16_t h);
    void (__far __cdecl *recover_rect)(int16_t x, int16_t y, int16_t w, int16_t h);

    /* Drawing primitives */
    void (__far __cdecl *putpixel)(int16_t x, int16_t y, uint8_t val);
    uint8_t (__far __cdecl *getpixel)(int16_t x, int16_t y);
    void (__far __cdecl *hline)(int16_t x, int16_t y, int16_t w, uint8_t val);
    void (__far __cdecl *vline)(int16_t x, int16_t y, int16_t h, uint8_t val);
    void (__far __cdecl *line)(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t val);
    void (__far __cdecl *rect_fill)(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t pat);
    void (__far __cdecl *rect_frame)(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t val);
    void (__far __cdecl *rect_invert)(int16_t x, int16_t y, int16_t w, int16_t h);
    void (__far __cdecl *rect_shadow)(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t fill_pat);
    void (__far __cdecl *blit_bitmap)(int16_t x, int16_t y, int16_t w, int16_t h,
                                      const uint8_t __far *bits, uint8_t mode);

    /* Proportional font */
    int16_t (__far __cdecl *char_width)(char c);
    int16_t (__far __cdecl *text_width)(const char __far *s);
    void    (__far __cdecl *draw_text)(int16_t x, int16_t y, const char __far *s, uint8_t invert);
    void    (__far __cdecl *draw_text_clip)(int16_t x, int16_t y, int16_t max_w,
                                            const char __far *s, uint8_t invert);

    /* Cursor & unified input */
    void     (__far __cdecl *cursor_show)(void);
    void     (__far __cdecl *cursor_hide)(void);
    void     (__far __cdecl *cursor_move)(int16_t nx, int16_t ny);
    void     (__far __cdecl *cursor_set_icon)(const uint8_t __far *icon24x21);
    void     (__far __cdecl *input_poll)(uint16_t __far *out_key, uint8_t __far *out_click,
                                         uint8_t __far *out_rclick, int16_t __far *out_x,
                                         int16_t __far *out_y, uint8_t __far *out_btns);
    uint32_t (__far __cdecl *get_ticks)(void);

    /* UI toolkit: icons, menus, dialogs */
    const uint8_t __far * (__far __cdecl *get_icon)(uint8_t icon_id);
    uint8_t  (__far __cdecl *icon_for_file)(const char __far *name, uint8_t attr);
    void     (__far __cdecl *draw_icon)(int16_t x, int16_t y, const uint8_t __far *bits,
                                        const char __far *label, uint8_t selected);
    void     (__far __cdecl *draw_button)(int16_t x, int16_t y, int16_t w, int16_t h,
                                          const char __far *label, uint8_t focused);
    void     (__far __cdecl *menu_layout)(geos_fmenu_t __far *menus, uint8_t count);
    void     (__far __cdecl *menu_draw_bar)(const geos_fmenu_t __far *menus, uint8_t count, int8_t active_idx);
    uint16_t (__far __cdecl *menu_track)(const geos_fmenu_t __far *menus, uint8_t count, int8_t start_idx);
    void     (__far __cdecl *dlg_alert)(const char __far *title, const char __far *l1, const char __far *l2);
    int      (__far __cdecl *dlg_confirm)(const char __far *title, const char __far *l1, const char __far *l2);
    int      (__far __cdecl *dlg_input)(const char __far *title, const char __far *prompt,
                                        char __far *buf, uint16_t max_len);

    /* VLIR, Scrap & Swap-on-Demand */
    int  (__far __cdecl *vlir_create)(const char __far *path, uint8_t file_type,
                                      const char __far *author, const char __far *info,
                                      const uint8_t __far *icon);
    int  (__far __cdecl *vlir_read_header)(const char __far *path, vlir_header_t __far *hdr);
    int  (__far __cdecl *vlir_read_record)(const char __far *path, uint8_t rec_idx,
                                           void __far *buf, uint16_t max_len);
    int  (__far __cdecl *vlir_write_record)(const char __far *path, uint8_t rec_idx,
                                            const void __far *data, uint16_t len);
    void (__far __cdecl *scrap_get_dir)(char __far *out_dir, uint16_t max_len);
    int  (__far __cdecl *scrap_write_text)(const char __far *text, uint16_t len);
    int  (__far __cdecl *scrap_read_text)(char __far *buf, uint16_t max_len);
    int  (__far __cdecl *scrap_write_photo)(uint16_t w, uint16_t h,
                                            const uint8_t __far *bits, uint16_t byte_len);
    int  (__far __cdecl *scrap_read_photo)(uint16_t __far *out_w, uint16_t __far *out_h,
                                           uint8_t __far *bits, uint16_t max_len);
    int  (__far __cdecl *swap_save)(geos_swap_t __far *sw);
    void (__far __cdecl *swap_restore)(geos_swap_t __far *sw);

    /* Built-in Desk Accessories */
    void (__far __cdecl *da_notepad)(const char __far *opt_path);
    void (__far __cdecl *da_calculator)(void);
    void (__far __cdecl *da_sysinfo)(void);
    void (__far __cdecl *da_view_text)(const char __far *path);

    /* Supervisor handoff, cooperative task switching & session state */
    geos_session_t __far * (__far __cdecl *get_session)(void);
    void (__far __cdecl *exec_geo)(const char __far *geo_path, const char __far *args);
    void (__far __cdecl *exec_cli)(const char __far *prog_path, const char __far *args);
    void (__far __cdecl *request_quit)(void);
    void (__far __cdecl *app_exit)(uint8_t code);
    void (__far __cdecl *open_task_switcher)(void);
    uint8_t (__far __cdecl *task_count)(void);
} geos_api_t;

/* Cooperative Task Switcher context & yield reasons */
#define TASK_YIELD_EXIT     1
#define TASK_YIELD_SWITCH   2
#define TASK_YIELD_EXEC_GEO 3
#define TASK_YIELD_EXEC_CLI 4
#define TASK_YIELD_QUIT     5
#define TASK_YIELD_EXEC_DA  6

typedef struct {
    uint16_t cs;
    uint16_t ip;
    uint16_t ss;
    uint16_t sp;
    uint16_t es;
    uint8_t  is_resumed;
    uint8_t  pad;
} geos_task_ctx_t;

/* Assembly IVT hook & task context-switch helpers (linked into GEOS.EXE) */
extern void __cdecl geos_int60_install(uint16_t api_seg, uint16_t api_off, uint16_t api_sp);
extern void __cdecl geos_int60_uninstall(void);
extern uint16_t __cdecl geos_task_resume(geos_task_ctx_t *ctx);
extern void __cdecl geos_task_yield(uint16_t reason, geos_task_ctx_t *save_ctx);

#ifdef __WATCOMC__
/* Client-side helper for .GEO / .DA apps to discover resident GEOS.EXE */
static __inline const geos_api_t __far *geos_api_connect(void) {
    const volatile uint32_t __far *ivt60 =
        (const volatile uint32_t __far *)MK_FP(0x0000, 0x0060 * 4);
    uint16_t r_ax = 0, r_es = 0, r_bx = 0;

    if (*ivt60 == 0UL) return (const geos_api_t __far *)0;

    __asm {
        mov ax, 0x4745
        int 0x60
        mov r_ax, ax
        mov r_es, es
        mov r_bx, bx
    }
    if (r_ax != GEOS_API_MAGIC_ACK) {
        return (const geos_api_t __far *)0;
    }
    return (const geos_api_t __far *)MK_FP(r_es, r_bx);
}
#endif

#endif /* HOBBYOS_GEOS_API_H */
