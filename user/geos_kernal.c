/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Resident GEOS Kernal (/BIN/GEOS.EXE)
 * Provides the INT 0x60 geos_api_t resident GUI/VLIR/Scrap/Swap-on-Demand
 * runtime and the single-tasking supervisor loop that launches /GEOS/DESKTOP.GEO
 * and native .GEO applications seamlessly with zero text-mode flicker.
 */

#include "geos_api.h"

/* Marshaling scratch buffers + 4 KB API stack in GEOS.EXE DGROUP */
static uint8_t       s_api_stack[4096];
static char          s_str1[128];
static char          s_str2[128];
static char          s_str3[128];
static uint8_t       s_icon_copy[GEOS_ICON_BYTES];
static uint8_t       s_drag_icon_copy[GEOS_ICON_BYTES];
static uint8_t       s_bmp_copy[256];

/* Marshaled menu tables for cross-segment DoMenu */
static geos_menu_t      s_m_hdrs[GEOS_MAX_MENUS];
static geos_menu_item_t s_m_items[GEOS_MAX_MENUS][GEOS_MAX_MENU_ITEMS];
static char             s_m_titles[GEOS_MAX_MENUS][20];
static char             s_m_labels[GEOS_MAX_MENUS][GEOS_MAX_MENU_ITEMS][28];

/* Resident desktop session & supervisor handoff state */
static geos_session_t s_session;

#define NEXT_NONE 0
#define NEXT_GEO  1
#define NEXT_CLI  2

static uint8_t s_next_mode = NEXT_NONE;
static char    s_next_path[96];
static char    s_next_args[160];
static uint8_t s_quit_requested = 0;

static void far_to_near_str(char *dst, const char __far *src, uint16_t max_len) {
    uint16_t i = 0;
    if (!src || max_len == 0) {
        if (max_len > 0) dst[0] = '\0';
        return;
    }
    while (i + 1 < max_len && src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void near_to_far_str(char __far *dst, const char *src, uint16_t max_len) {
    uint16_t i = 0;
    if (!dst || max_len == 0) return;
    while (i + 1 < max_len && src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static uint8_t marshal_menus(const geos_fmenu_t __far *fmenus, uint8_t count) {
    uint8_t i, j;
    if (count > GEOS_MAX_MENUS) count = GEOS_MAX_MENUS;
    for (i = 0; i < count; i++) {
        uint8_t ic = fmenus[i].count;
        if (ic > GEOS_MAX_MENU_ITEMS) ic = GEOS_MAX_MENU_ITEMS;
        far_to_near_str(s_m_titles[i], fmenus[i].title, sizeof(s_m_titles[i]));
        s_m_hdrs[i].title = s_m_titles[i];
        s_m_hdrs[i].x     = fmenus[i].x;
        s_m_hdrs[i].w     = fmenus[i].w;
        s_m_hdrs[i].count = ic;
        s_m_hdrs[i].items = s_m_items[i];
        for (j = 0; j < ic; j++) {
            if (fmenus[i].items[j].label) {
                far_to_near_str(s_m_labels[i][j], fmenus[i].items[j].label, sizeof(s_m_labels[i][j]));
                s_m_items[i][j].label = s_m_labels[i][j];
            } else {
                s_m_items[i][j].label = 0;
            }
            s_m_items[i][j].cmd_id  = fmenus[i].items[j].cmd_id;
            s_m_items[i][j].enabled = fmenus[i].items[j].enabled;
        }
    }
    return count;
}

/* =========================================================================
 * Resident API Implementations (invoked via _geos_thunk_common with SS==DS)
 * ========================================================================= */
uint8_t __far * __far __cdecl api_fb_ptr(void) { return geos_fb_ptr(); }
void __far __cdecl api_dirty_add(int16_t x, int16_t y, int16_t w, int16_t h) { geos_dirty_add(x, y, w, h); }
void __far __cdecl api_dirty_all(void) { geos_dirty_all(); }
void __far __cdecl api_flush(void) { geos_flush(); }
void __far __cdecl api_bg_capture_all(void) { geos_bg_capture_all(); }
void __far __cdecl api_bg_save_rect(int16_t x, int16_t y, int16_t w, int16_t h) { geos_bg_save_rect(x, y, w, h); }
void __far __cdecl api_recover_rect(int16_t x, int16_t y, int16_t w, int16_t h) { geos_recover_rect(x, y, w, h); }

void __far __cdecl api_putpixel(int16_t x, int16_t y, uint8_t val) { geos_putpixel(x, y, val); }
uint8_t __far __cdecl api_getpixel(int16_t x, int16_t y) { return geos_getpixel(x, y); }
void __far __cdecl api_hline(int16_t x, int16_t y, int16_t w, uint8_t val) { geos_hline(x, y, w, val); }
void __far __cdecl api_vline(int16_t x, int16_t y, int16_t h, uint8_t val) { geos_vline(x, y, h, val); }
void __far __cdecl api_line(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t val) { geos_line(x0, y0, x1, y1, val); }
void __far __cdecl api_rect_fill(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t pat) { geos_rect_fill(x, y, w, h, pat); }
void __far __cdecl api_rect_frame(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t val) { geos_rect_frame(x, y, w, h, val); }
void __far __cdecl api_rect_invert(int16_t x, int16_t y, int16_t w, int16_t h) { geos_rect_invert(x, y, w, h); }
void __far __cdecl api_rect_shadow(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t fill_pat) { geos_rect_shadow(x, y, w, h, fill_pat); }

void __far __cdecl api_blit_bitmap(int16_t x, int16_t y, int16_t w, int16_t h,
                                   const uint8_t __far *bits, uint8_t mode) {
    uint16_t stride = (uint16_t)((w + 7) >> 3);
    uint16_t bytes = stride * (uint16_t)h;
    if (!bits || bytes == 0) return;
    if (bytes <= sizeof(s_bmp_copy)) {
        g_fmemcpy((void __far *)s_bmp_copy, bits, bytes);
        geos_blit_bitmap(x, y, w, h, s_bmp_copy, mode);
    } else {
        int16_t r;
        if (stride > sizeof(s_bmp_copy)) return;
        for (r = 0; r < h; r++) {
            g_fmemcpy((void __far *)s_bmp_copy, bits + (uint16_t)r * stride, stride);
            geos_blit_bitmap(x, y + r, w, 1, s_bmp_copy, mode);
        }
    }
}

int16_t __far __cdecl api_char_width(char c) { return geos_char_width(c); }

int16_t __far __cdecl api_text_width(const char __far *s) {
    far_to_near_str(s_str1, s, sizeof(s_str1));
    return geos_text_width(s_str1);
}

void __far __cdecl api_draw_text(int16_t x, int16_t y, const char __far *s, uint8_t invert) {
    far_to_near_str(s_str1, s, sizeof(s_str1));
    geos_draw_text(x, y, s_str1, invert);
}

void __far __cdecl api_draw_text_clip(int16_t x, int16_t y, int16_t max_w,
                                      const char __far *s, uint8_t invert) {
    far_to_near_str(s_str1, s, sizeof(s_str1));
    geos_draw_text_clip(x, y, max_w, s_str1, invert);
}

void __far __cdecl api_cursor_show(void) { geos_cursor_show(); }
void __far __cdecl api_cursor_hide(void) { geos_cursor_hide(); }
void __far __cdecl api_cursor_move(int16_t nx, int16_t ny) { geos_cursor_move(nx, ny); }

void __far __cdecl api_cursor_set_icon(const uint8_t __far *icon24x21) {
    if (!icon24x21) {
        geos_cursor_set_icon(0);
    } else {
        g_fmemcpy((void __far *)s_drag_icon_copy, icon24x21, GEOS_ICON_BYTES);
        geos_cursor_set_icon(s_drag_icon_copy);
    }
}

void __far __cdecl api_input_poll(uint16_t __far *out_key, uint8_t __far *out_click,
                                  uint8_t __far *out_rclick, int16_t __far *out_x,
                                  int16_t __far *out_y, uint8_t __far *out_btns) {
    uint16_t k;
    uint8_t c, rc;
    geos_input_poll(&k, &c, &rc);
    if (out_key)    *out_key = k;
    if (out_click)  *out_click = c;
    if (out_rclick) *out_rclick = rc;
    if (out_x)      *out_x = g_input.x;
    if (out_y)      *out_y = g_input.y;
    if (out_btns)   *out_btns = g_input.buttons;
}

uint32_t __far __cdecl api_get_ticks(void) { return geos_get_ticks(); }

const uint8_t __far * __far __cdecl api_get_icon(uint8_t icon_id) {
    return (const uint8_t __far *)geos_get_icon(icon_id);
}

uint8_t __far __cdecl api_icon_for_file(const char __far *name, uint8_t attr) {
    far_to_near_str(s_str1, name, sizeof(s_str1));
    return geos_icon_for_file(s_str1, attr);
}

void __far __cdecl api_draw_icon(int16_t x, int16_t y, const uint8_t __far *bits,
                                 const char __far *label, uint8_t selected) {
    g_fmemcpy((void __far *)s_icon_copy, bits, GEOS_ICON_BYTES);
    far_to_near_str(s_str1, label, sizeof(s_str1));
    geos_draw_icon(x, y, s_icon_copy, s_str1, selected);
}

void __far __cdecl api_draw_button(int16_t x, int16_t y, int16_t w, int16_t h,
                                   const char __far *label, uint8_t focused) {
    far_to_near_str(s_str1, label, sizeof(s_str1));
    geos_draw_button(x, y, w, h, s_str1, focused);
}

void __far __cdecl api_menu_layout(geos_fmenu_t __far *menus, uint8_t count) {
    uint8_t i;
    uint8_t n = marshal_menus(menus, count);
    geos_menu_layout(s_m_hdrs, n);
    for (i = 0; i < n; i++) {
        menus[i].x = s_m_hdrs[i].x;
        menus[i].w = s_m_hdrs[i].w;
    }
}

void __far __cdecl api_menu_draw_bar(const geos_fmenu_t __far *menus,
                                     uint8_t count, int8_t active_idx) {
    uint8_t n = marshal_menus(menus, count);
    geos_menu_draw_bar(s_m_hdrs, n, active_idx);
}

uint16_t __far __cdecl api_menu_track(const geos_fmenu_t __far *menus,
                                      uint8_t count, int8_t start_idx) {
    uint8_t n = marshal_menus(menus, count);
    return geos_menu_track(s_m_hdrs, n, start_idx);
}

void __far __cdecl api_dlg_alert(const char __far *title,
                                 const char __far *l1, const char __far *l2) {
    far_to_near_str(s_str1, title, sizeof(s_str1));
    far_to_near_str(s_str2, l1, sizeof(s_str2));
    far_to_near_str(s_str3, l2, sizeof(s_str3));
    geos_dlg_alert(title ? s_str1 : 0, l1 ? s_str2 : 0, l2 ? s_str3 : 0);
}

int __far __cdecl api_dlg_confirm(const char __far *title,
                                  const char __far *l1, const char __far *l2) {
    far_to_near_str(s_str1, title, sizeof(s_str1));
    far_to_near_str(s_str2, l1, sizeof(s_str2));
    far_to_near_str(s_str3, l2, sizeof(s_str3));
    return geos_dlg_confirm(title ? s_str1 : 0, l1 ? s_str2 : 0, l2 ? s_str3 : 0);
}

int __far __cdecl api_dlg_input(const char __far *title, const char __far *prompt,
                                char __far *buf, uint16_t max_len) {
    int rc;
    uint16_t cap = (max_len > sizeof(s_str3)) ? (uint16_t)sizeof(s_str3) : max_len;
    far_to_near_str(s_str1, title, sizeof(s_str1));
    far_to_near_str(s_str2, prompt, sizeof(s_str2));
    far_to_near_str(s_str3, buf, cap);
    rc = geos_dlg_input(title ? s_str1 : 0, prompt ? s_str2 : 0, s_str3, cap);
    if (rc && buf) near_to_far_str(buf, s_str3, max_len);
    return rc;
}

int __far __cdecl api_vlir_create(const char __far *path, uint8_t file_type,
                                  const char __far *author, const char __far *info,
                                  const uint8_t __far *icon) {
    far_to_near_str(s_str1, path, sizeof(s_str1));
    far_to_near_str(s_str2, author, sizeof(s_str2));
    far_to_near_str(s_str3, info, sizeof(s_str3));
    if (icon) {
        g_fmemcpy((void __far *)s_icon_copy, icon, GEOS_ICON_BYTES);
        return vlir_create(s_str1, file_type, author ? s_str2 : 0, info ? s_str3 : 0, s_icon_copy);
    }
    return vlir_create(s_str1, file_type, author ? s_str2 : 0, info ? s_str3 : 0, 0);
}

int __far __cdecl api_vlir_read_header(const char __far *path, vlir_header_t __far *hdr) {
    static vlir_header_t tmp;
    int rc;
    far_to_near_str(s_str1, path, sizeof(s_str1));
    rc = vlir_read_header(s_str1, &tmp);
    if (rc == 0 && hdr) g_fmemcpy(hdr, (const void __far *)&tmp, sizeof(tmp));
    return rc;
}

int __far __cdecl api_vlir_read_record(const char __far *path, uint8_t rec_idx,
                                       void __far *buf, uint16_t max_len) {
    far_to_near_str(s_str1, path, sizeof(s_str1));
    return vlir_read_record(s_str1, rec_idx, buf, max_len);
}

int __far __cdecl api_vlir_write_record(const char __far *path, uint8_t rec_idx,
                                        const void __far *data, uint16_t len) {
    far_to_near_str(s_str1, path, sizeof(s_str1));
    return vlir_write_record(s_str1, rec_idx, data, len);
}

void __far __cdecl api_scrap_get_dir(char __far *out_dir, uint16_t max_len) {
    geos_scrap_get_dir(s_str1, sizeof(s_str1));
    near_to_far_str(out_dir, s_str1, max_len);
}

int __far __cdecl api_scrap_write_text(const char __far *text, uint16_t len) {
    uint16_t n = (len >= sizeof(s_str1)) ? (uint16_t)(sizeof(s_str1) - 1) : len;
    if (n > 0) g_fmemcpy((void __far *)s_str1, text, n);
    s_str1[n] = '\0';
    return geos_scrap_write_text(s_str1, n);
}

int __far __cdecl api_scrap_read_text(char __far *buf, uint16_t max_len) {
    uint16_t cap = (max_len > sizeof(s_str1)) ? (uint16_t)sizeof(s_str1) : max_len;
    int rd = geos_scrap_read_text(s_str1, cap);
    if (rd >= 0 && buf && max_len > 0) near_to_far_str(buf, s_str1, max_len);
    return rd;
}

int __far __cdecl api_scrap_write_photo(uint16_t w, uint16_t h,
                                        const uint8_t __far *bits, uint16_t byte_len) {
    return geos_scrap_write_photo(w, h, bits, byte_len);
}

int __far __cdecl api_scrap_read_photo(uint16_t __far *out_w, uint16_t __far *out_h,
                                       uint8_t __far *bits, uint16_t max_len) {
    uint16_t pw, ph;
    int rd = geos_scrap_read_photo(&pw, &ph, bits, max_len);
    if (out_w) *out_w = pw;
    if (out_h) *out_h = ph;
    return rd;
}

int __far __cdecl api_swap_save(geos_swap_t __far *sw) {
    geos_swap_t tmp;
    int rc = geos_swap_save(&tmp);
    if (sw) g_fmemcpy(sw, (const void __far *)&tmp, sizeof(tmp));
    return rc;
}

void __far __cdecl api_swap_restore(geos_swap_t __far *sw) {
    geos_swap_t tmp;
    if (!sw) return;
    g_fmemcpy((void __far *)&tmp, sw, sizeof(tmp));
    geos_swap_restore(&tmp);
    g_fmemcpy(sw, (const void __far *)&tmp, sizeof(tmp));
}

void __far __cdecl api_da_notepad(const char __far *opt_path) {
    if (opt_path && opt_path[0]) {
        far_to_near_str(s_str1, opt_path, sizeof(s_str1));
        geos_da_notepad(s_str1);
    } else {
        geos_da_notepad(0);
    }
}

void __far __cdecl api_da_calculator(void) { geos_da_calculator(); }
void __far __cdecl api_da_sysinfo(void) { geos_da_sysinfo(); }

void __far __cdecl api_da_view_text(const char __far *path) {
    far_to_near_str(s_str1, path, sizeof(s_str1));
    geos_da_view_text(s_str1);
}

geos_session_t __far * __far __cdecl api_get_session(void) {
    return (geos_session_t __far *)&s_session;
}

void __far __cdecl api_exec_geo(const char __far *geo_path, const char __far *args) {
    far_to_near_str(s_next_path, geo_path, sizeof(s_next_path));
    far_to_near_str(s_next_args, args, sizeof(s_next_args));
    s_next_mode = NEXT_GEO;
}

void __far __cdecl api_exec_cli(const char __far *prog_path, const char __far *args) {
    far_to_near_str(s_next_path, prog_path, sizeof(s_next_path));
    far_to_near_str(s_next_args, args, sizeof(s_next_args));
    s_next_mode = NEXT_CLI;
}

void __far __cdecl api_request_quit(void) {
    s_quit_requested = 1;
}

/* Stack-switching assembly thunks declared in user/geos_int60.asm */
extern uint8_t __far * __far __cdecl thunk_fb_ptr(void);
extern void __far __cdecl thunk_dirty_add(int16_t, int16_t, int16_t, int16_t);
extern void __far __cdecl thunk_dirty_all(void);
extern void __far __cdecl thunk_flush(void);
extern void __far __cdecl thunk_bg_capture_all(void);
extern void __far __cdecl thunk_bg_save_rect(int16_t, int16_t, int16_t, int16_t);
extern void __far __cdecl thunk_recover_rect(int16_t, int16_t, int16_t, int16_t);
extern void __far __cdecl thunk_putpixel(int16_t, int16_t, uint8_t);
extern uint8_t __far __cdecl thunk_getpixel(int16_t, int16_t);
extern void __far __cdecl thunk_hline(int16_t, int16_t, int16_t, uint8_t);
extern void __far __cdecl thunk_vline(int16_t, int16_t, int16_t, uint8_t);
extern void __far __cdecl thunk_line(int16_t, int16_t, int16_t, int16_t, uint8_t);
extern void __far __cdecl thunk_rect_fill(int16_t, int16_t, int16_t, int16_t, uint8_t);
extern void __far __cdecl thunk_rect_frame(int16_t, int16_t, int16_t, int16_t, uint8_t);
extern void __far __cdecl thunk_rect_invert(int16_t, int16_t, int16_t, int16_t);
extern void __far __cdecl thunk_rect_shadow(int16_t, int16_t, int16_t, int16_t, uint8_t);
extern void __far __cdecl thunk_blit_bitmap(int16_t, int16_t, int16_t, int16_t, const uint8_t __far *, uint8_t);
extern int16_t __far __cdecl thunk_char_width(char);
extern int16_t __far __cdecl thunk_text_width(const char __far *);
extern void __far __cdecl thunk_draw_text(int16_t, int16_t, const char __far *, uint8_t);
extern void __far __cdecl thunk_draw_text_clip(int16_t, int16_t, int16_t, const char __far *, uint8_t);
extern void __far __cdecl thunk_cursor_show(void);
extern void __far __cdecl thunk_cursor_hide(void);
extern void __far __cdecl thunk_cursor_move(int16_t, int16_t);
extern void __far __cdecl thunk_cursor_set_icon(const uint8_t __far *);
extern void __far __cdecl thunk_input_poll(uint16_t __far *, uint8_t __far *, uint8_t __far *, int16_t __far *, int16_t __far *, uint8_t __far *);
extern uint32_t __far __cdecl thunk_get_ticks(void);
extern const uint8_t __far * __far __cdecl thunk_get_icon(uint8_t);
extern uint8_t __far __cdecl thunk_icon_for_file(const char __far *, uint8_t);
extern void __far __cdecl thunk_draw_icon(int16_t, int16_t, const uint8_t __far *, const char __far *, uint8_t);
extern void __far __cdecl thunk_draw_button(int16_t, int16_t, int16_t, int16_t, const char __far *, uint8_t);
extern void __far __cdecl thunk_menu_layout(geos_fmenu_t __far *, uint8_t);
extern void __far __cdecl thunk_menu_draw_bar(const geos_fmenu_t __far *, uint8_t, int8_t);
extern uint16_t __far __cdecl thunk_menu_track(const geos_fmenu_t __far *, uint8_t, int8_t);
extern void __far __cdecl thunk_dlg_alert(const char __far *, const char __far *, const char __far *);
extern int __far __cdecl thunk_dlg_confirm(const char __far *, const char __far *, const char __far *);
extern int __far __cdecl thunk_dlg_input(const char __far *, const char __far *, char __far *, uint16_t);
extern int __far __cdecl thunk_vlir_create(const char __far *, uint8_t, const char __far *, const char __far *, const uint8_t __far *);
extern int __far __cdecl thunk_vlir_read_header(const char __far *, vlir_header_t __far *);
extern int __far __cdecl thunk_vlir_read_record(const char __far *, uint8_t, void __far *, uint16_t);
extern int __far __cdecl thunk_vlir_write_record(const char __far *, uint8_t, const void __far *, uint16_t);
extern void __far __cdecl thunk_scrap_get_dir(char __far *, uint16_t);
extern int __far __cdecl thunk_scrap_write_text(const char __far *, uint16_t);
extern int __far __cdecl thunk_scrap_read_text(char __far *, uint16_t);
extern int __far __cdecl thunk_scrap_write_photo(uint16_t, uint16_t, const uint8_t __far *, uint16_t);
extern int __far __cdecl thunk_scrap_read_photo(uint16_t __far *, uint16_t __far *, uint8_t __far *, uint16_t);
extern int __far __cdecl thunk_swap_save(geos_swap_t __far *);
extern void __far __cdecl thunk_swap_restore(geos_swap_t __far *);
extern void __far __cdecl thunk_da_notepad(const char __far *);
extern void __far __cdecl thunk_da_calculator(void);
extern void __far __cdecl thunk_da_sysinfo(void);
extern void __far __cdecl thunk_da_view_text(const char __far *);
extern geos_session_t __far * __far __cdecl thunk_get_session(void);
extern void __far __cdecl thunk_exec_geo(const char __far *, const char __far *);
extern void __far __cdecl thunk_exec_cli(const char __far *, const char __far *);
extern void __far __cdecl thunk_request_quit(void);

/* Master API table exposed via INT 0x60 */
static geos_api_t s_api = {
    GEOS_API_VERSION,
    sizeof(geos_api_t),
    0,
    0,
    thunk_fb_ptr,
    thunk_dirty_add,
    thunk_dirty_all,
    thunk_flush,
    thunk_bg_capture_all,
    thunk_bg_save_rect,
    thunk_recover_rect,
    thunk_putpixel,
    thunk_getpixel,
    thunk_hline,
    thunk_vline,
    thunk_line,
    thunk_rect_fill,
    thunk_rect_frame,
    thunk_rect_invert,
    thunk_rect_shadow,
    thunk_blit_bitmap,
    thunk_char_width,
    thunk_text_width,
    thunk_draw_text,
    thunk_draw_text_clip,
    thunk_cursor_show,
    thunk_cursor_hide,
    thunk_cursor_move,
    thunk_cursor_set_icon,
    thunk_input_poll,
    thunk_get_ticks,
    thunk_get_icon,
    thunk_icon_for_file,
    thunk_draw_icon,
    thunk_draw_button,
    thunk_menu_layout,
    thunk_menu_draw_bar,
    thunk_menu_track,
    thunk_dlg_alert,
    thunk_dlg_confirm,
    thunk_dlg_input,
    thunk_vlir_create,
    thunk_vlir_read_header,
    thunk_vlir_read_record,
    thunk_vlir_write_record,
    thunk_scrap_get_dir,
    thunk_scrap_write_text,
    thunk_scrap_read_text,
    thunk_scrap_write_photo,
    thunk_scrap_read_photo,
    thunk_swap_save,
    thunk_swap_restore,
    thunk_da_notepad,
    thunk_da_calculator,
    thunk_da_sysinfo,
    thunk_da_view_text,
    thunk_get_session,
    thunk_exec_geo,
    thunk_exec_cli,
    thunk_request_quit
};

/* =========================================================================
 * Automated Headless Self-Test (/t or /test)
 * Verifies INT 0x60 resident API, DESKTOP.GEO /t, and GEOPAINT.GEO /t!
 * ========================================================================= */
static int run_self_test(uint8_t force_cga) {
    const geos_api_t __far *probe;
    int rc;

    os_puts("GEOS Kernal: Running Phase 2A self-test...\n");

    rc = geos_gfx_init(force_cga);
    if (rc != 0) {
        os_puts("GEOS TEST FAIL: graphics init\n");
        return 1;
    }

    s_api.video_mode = g_video_mode;
    s_api.has_hw_mouse = g_input.has_hw_mouse;
    geos_int60_install(get_ds(), (uint16_t)&s_api, (uint16_t)(s_api_stack + sizeof(s_api_stack)));

    probe = geos_api_connect();
    if (!probe || probe->version != GEOS_API_VERSION) {
        geos_int60_uninstall();
        geos_gfx_shutdown();
        os_puts("GEOS TEST FAIL: INT 0x60 probe\n");
        return 1;
    }

    /* Exercise standalone DESKTOP.GEO and GEOPAINT.GEO over live INT 0x60 */
    if (os_exec("/GEOS/DESKTOP.GEO", "/t") != 0) {
        geos_int60_uninstall();
        geos_gfx_shutdown();
        os_puts("GEOS TEST FAIL: DESKTOP.GEO /t\n");
        return 1;
    }
    if (os_exec("/GEOS/APPS/GEOPAINT.GEO", "/t") != 0) {
        geos_int60_uninstall();
        geos_gfx_shutdown();
        os_puts("GEOS TEST FAIL: GEOPAINT.GEO /t\n");
        return 1;
    }

    geos_int60_uninstall();
    geos_gfx_shutdown();
    os_puts("GEOS: ALL PHASE 2A TESTS PASSED! (INT60/Kernal/DESKTOP.GEO/GEOPAINT.GEO)\n");
    return 0;
}

/* =========================================================================
 * Main Resident GEOS Kernal Supervisor Entry Point
 * ========================================================================= */
void app_main(void) {
    const char *args = os_get_args();
    uint8_t force_cga = 0;
    uint8_t self_test = 0;
    char initial_app[96];
    char cur_app[96];
    char cur_args[160];
    int rc;

    initial_app[0] = '\0';
    cur_args[0] = '\0';
    g_memset(&s_session, 0, sizeof(s_session));

    /* Parse CLI flags (/t, /cga) and optional direct .GEO app path */
    if (args) {
        const char *p = args;
        while (*p == ' ') p++;
        while (*p) {
            if (*p == '/' || *p == '-') {
                if ((p[1] == 't' || p[1] == 'T') && (p[2] == '\0' || p[2] == ' ')) {
                    self_test = 1;
                    p += 2;
                } else if ((p[1] == 'c' || p[1] == 'C') && (p[2] == 'g' || p[2] == 'G')) {
                    force_cga = 1;
                    while (*p && *p != ' ') p++;
                } else {
                    /* Could be an absolute path like /GEOS/APPS/GEOPAINT.GEO */
                    uint16_t n = 0;
                    while (*p && *p != ' ' && n + 1 < sizeof(initial_app)) {
                        initial_app[n++] = *p++;
                    }
                    initial_app[n] = '\0';
                }
            } else if (initial_app[0] == '\0') {
                uint16_t n = 0;
                while (*p && *p != ' ' && n + 1 < sizeof(initial_app)) {
                    initial_app[n++] = *p++;
                }
                initial_app[n] = '\0';
            } else {
                g_strncpy(cur_args, p, sizeof(cur_args));
                break;
            }
            while (*p == ' ') p++;
        }
    }

    if (self_test) {
        os_exit((uint8_t)run_self_test(force_cga));
    }

    rc = geos_gfx_init(force_cga);
    if (rc == -2) {
        os_puts("GEOS requires CGA, EGA, or VGA graphics.\n");
        os_exit(1);
    } else if (rc != 0) {
        os_puts("GEOS: Out of conventional memory for framebuffer.\n");
        os_exit(1);
    }

    s_api.video_mode = g_video_mode;
    s_api.has_hw_mouse = g_input.has_hw_mouse;
    geos_int60_install(get_ds(), (uint16_t)&s_api, (uint16_t)(s_api_stack + sizeof(s_api_stack)));

    if (initial_app[0]) g_strcpy(cur_app, initial_app);
    else                g_strcpy(cur_app, "/GEOS/DESKTOP.GEO");

    /* Resident GEOS Supervisor Loop */
    while (!s_quit_requested) {
        s_next_mode = NEXT_NONE;
        s_next_path[0] = '\0';
        s_next_args[0] = '\0';

        geos_cursor_set_icon(0);
        rc = os_exec(cur_app, cur_args);

        if (s_quit_requested) break;

        if (s_next_mode == NEXT_GEO && s_next_path[0]) {
            /* Kernel auto-restores text mode when any child exits; re-enter GEOS gfx mode */
            if (os_gfx_get_mode() == OS_MODE_TEXT_80x25) {
                geos_gfx_reenter();
            }
            g_strcpy(cur_app, s_next_path);
            g_strcpy(cur_args, s_next_args);
        } else if (s_next_mode == NEXT_CLI && s_next_path[0]) {
            /* Drop cleanly to 80x25 text mode for a standard hobbyOS CLI app */
            geos_cursor_hide();
            os_set_break_mode(BREAK_MODE_NORMAL);
            os_gfx_set_mode(OS_MODE_TEXT_80x25);
            os_cls(ATTR_DEFAULT);

            os_exec(s_next_path, s_next_args);

            os_puts("\n[Press any key to return to GEOS deskTop...]");
            os_getc();

            geos_gfx_reenter();
            g_strcpy(cur_app, "/GEOS/DESKTOP.GEO");
            cur_args[0] = '\0';
        } else {
            /* App exited normally: if it wasn't DESKTOP.GEO, reload DESKTOP.GEO! */
            if (g_stricmp(cur_app, "/GEOS/DESKTOP.GEO") != 0 && rc >= 0) {
                if (os_gfx_get_mode() == OS_MODE_TEXT_80x25) {
                    geos_gfx_reenter();
                }
                g_strcpy(cur_app, "/GEOS/DESKTOP.GEO");
                cur_args[0] = '\0';
            } else {
                break;
            }
        }
    }

    geos_cursor_hide();
    geos_int60_uninstall();
    geos_gfx_shutdown();
    os_exit(0);
}
