/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS GEOS-Inspired Desk Accessories (Swap-on-Demand):
 * - Note Pad: multi-page VLIR-backed notepad with dog-eared page flip & Scrap
 * - Calculator: classic desk calculator with Copy-to-Scrap (strict 8086 math)
 * - System Info / Clock: live BDA clock, CPU/Video/RAM/EMS/Scrap/Swap readout
 * - Quick Text Viewer: scrollable viewer for .TXT/.C/.ASM/.SH/TEXT.SCR
 */

#include "geos.h"

static int pt_in(int16_t px, int16_t py, int16_t x, int16_t y, int16_t w, int16_t h) {
    return (px >= x && px < x + w && py >= y && py < y + h);
}

/* Draw classic GEOS dog-eared page curl in bottom-left corner of a card */
static void draw_dog_ear(int16_t x, int16_t y, int16_t sz) {
    int16_t i;
    /* Clear triangle below diagonal to stipple/shadow, draw fold flap */
    geos_rect_fill(x, y, sz, sz, PAT_WHITE);
    geos_hline(x, y, sz, 0);
    geos_vline(x + sz - 1, y, sz, 0);
    for (i = 0; i < sz; i++) {
        geos_putpixel(x + i, y + i, 0);
        if (i + 1 < sz) {
            geos_hline(x, y + i + 1, i + 1, 0); /* dark underside curl */
        }
    }
    /* Tiny '+' arrow hint on flap */
    geos_hline(x + sz - 8, y + 4, 5, 0);
    geos_vline(x + sz - 6, y + 2, 5, 0);
}

/* Draw DA window frame with title bar and top-left [X] close box */
static void draw_da_window(int16_t x, int16_t y, int16_t w, int16_t h, const char *title) {
    geos_rect_shadow(x, y, w, h, PAT_WHITE);
    geos_rect_fill(x + 1, y + 1, w - 2, 13, PAT_BLACK);
    /* Close box [X] */
    geos_rect_fill(x + 4, y + 3, 9, 9, PAT_WHITE);
    geos_putpixel(x + 6, y + 5, 0); geos_putpixel(x + 10, y + 5, 0);
    geos_putpixel(x + 7, y + 6, 0); geos_putpixel(x + 9, y + 6, 0);
    geos_putpixel(x + 8, y + 7, 0);
    geos_putpixel(x + 7, y + 8, 0); geos_putpixel(x + 9, y + 8, 0);
    geos_putpixel(x + 6, y + 9, 0); geos_putpixel(x + 10, y + 9, 0);
    geos_draw_text_clip(x + 18, y + 4, w - 24, title, 1);
}

/* =========================================================================
 * Desk Accessory 1: VLIR Multi-Page Note Pad
 * ========================================================================= */
#define NP_BUF_MAX  512
#define NP_MAX_PAGES 16

static char s_np_buf[NP_BUF_MAX];

static void np_load_page(const char *path, uint8_t page, uint16_t *out_len) {
    int rd;
    g_memset(s_np_buf, 0, sizeof(s_np_buf));
    rd = vlir_read_record(path, page, (void __far *)s_np_buf, NP_BUF_MAX - 1);
    if (rd < 0) rd = 0;
    s_np_buf[rd] = '\0';
    *out_len = (uint16_t)rd;
}

static void np_save_page(const char *path, uint8_t page, uint16_t len) {
    vlir_write_record(path, page, (const void __far *)s_np_buf, len);
}

static void np_delete_range(uint16_t *len, uint16_t *cur, uint16_t *anchor) {
    uint16_t s0 = (*cur < *anchor) ? *cur : *anchor;
    uint16_t s1 = (*cur > *anchor) ? *cur : *anchor;
    uint16_t diff = s1 - s0;
    uint16_t i;
    if (diff == 0) return;
    for (i = s0; i + diff <= *len; i++) {
        s_np_buf[i] = s_np_buf[i + diff];
    }
    *len -= diff;
    *cur = s0;
    *anchor = s0;
}

static uint16_t np_hit_char(int16_t x, int16_t y, int16_t w, int16_t h,
                            const char *txt, uint16_t len, int16_t mx, int16_t my) {
    int16_t cx = x, cy = y;
    uint16_t i;
    for (i = 0; i < len && cy + GEOS_FONT_H <= y + h; i++) {
        char c = txt[i];
        if (c == '\n' || c == '\r') {
            if (my < cy + GEOS_FONT_H + 1) return i;
            cx = x;
            cy += GEOS_FONT_H + 1;
            continue;
        }
        {
            int16_t cw = geos_char_width(c);
            if (cx + cw > x + w) {
                if (my < cy + GEOS_FONT_H + 1) return i;
                cx = x;
                cy += GEOS_FONT_H + 1;
            }
            if (my >= cy && my < cy + GEOS_FONT_H + 1 && mx < cx + (cw >> 1)) {
                return i;
            }
            cx += cw;
        }
    }
    return len;
}

static void np_render_text(int16_t x, int16_t y, int16_t w, int16_t h,
                           const char *txt, uint16_t len, uint16_t cur, uint16_t anchor) {
    int16_t cx = x, cy = y;
    int16_t caret_x = x, caret_y = y;
    uint16_t s0 = (cur < anchor) ? cur : anchor;
    uint16_t s1 = (cur > anchor) ? cur : anchor;
    uint16_t i;

    geos_rect_fill(x - 2, y - 2, w + 4, h + 4, PAT_WHITE);
    for (i = 0; i < len && cy + GEOS_FONT_H <= y + h; i++) {
        char c = txt[i];
        if (i == cur) { caret_x = cx; caret_y = cy; }
        if (c == '\n' || c == '\r') {
            cx = x;
            cy += GEOS_FONT_H + 1;
            continue;
        }
        {
            char tmp[2];
            int16_t cw;
            tmp[0] = c;
            tmp[1] = '\0';
            cw = geos_char_width(c);
            if (cx + cw > x + w) {
                cx = x;
                cy += GEOS_FONT_H + 1;
                if (cy + GEOS_FONT_H > y + h) break;
                if (i == cur) { caret_x = cx; caret_y = cy; }
            }
            if (i >= s0 && i < s1) {
                geos_rect_fill(cx, cy - 1, cw, GEOS_FONT_H + 1, PAT_BLACK);
                geos_draw_text(cx, cy, tmp, 1);
            } else {
                geos_draw_text(cx, cy, tmp, 0);
            }
            cx += cw;
        }
    }
    if (cur == len) { caret_x = cx; caret_y = cy; }
    if (s0 == s1 && caret_y + 8 <= y + h && caret_x + 2 <= x + w) {
        geos_vline(caret_x, caret_y, 8, 0);
    }
}

void geos_da_notepad(const char *opt_path) {
    geos_swap_t sw;
    char path[64];
    uint8_t page = 0;
    uint16_t len = 0, cur = 0, anchor = 0;
    uint8_t dirty_doc = 0;
    uint8_t redraw = 1;
    int16_t wx = 100, wy = 20, ww = 440, wh = 160;
    int16_t dog_sz = 18;

    if (opt_path && opt_path[0]) {
        g_strncpy(path, opt_path, sizeof(path));
    } else {
        os_mkdir("SYS:/GEOS");
        g_strcpy(path, "SYS:/GEOS/NOTEPAD.VLR");
    }

    if (os_file_size(path) < VLIR_HDR_SIZE) {
        vlir_create(path, VLIR_TYPE_NOTE, "hobbyOS", "GEOS Multi-Page Note Pad",
                    geos_get_icon(ICON_VLIR));
        g_strcpy(s_np_buf, "Welcome to hobbyOS GEOS Note Pad!\n"
                           "Stored as a 127-record VLIR container.\n"
                           "Click the dog-eared corner to flip pages,\n"
                           "or use Ctrl+C / Ctrl+V with TEXT.SCR.");
        vlir_write_record(path, 0, (const void __far *)s_np_buf, g_strlen(s_np_buf));
    }

    geos_swap_save(&sw);
    np_load_page(path, page, &len);
    cur = len;
    anchor = len;

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0, rclick = 0;
        uint8_t shift;

        if (redraw) {
            char title[64], num[8];
            g_strcpy(title, "Note Pad [VLIR] - Page ");
            g_u16_to_str((uint16_t)(page + 1), num);
            g_strcat(title, num);
            g_strcat(title, "/16");
            if (dirty_doc) g_strcat(title, " *");

            draw_da_window(wx, wy, ww, wh, title);
            np_render_text(wx + 10, wy + 20, ww - 20, wh - 48, s_np_buf, len, cur, anchor);
            geos_hline(wx + 1, wy + wh - 22, ww - 2, 0);
            draw_dog_ear(wx + 2, wy + wh - dog_sz - 2, dog_sz);
            geos_draw_button(wx + 32,  wy + wh - 19, 76, 15, "Copy Scrap", 0);
            geos_draw_button(wx + 114, wy + wh - 19, 80, 15, "Paste Scrap", 0);
            geos_draw_button(wx + 200, wy + wh - 19, 54, 15, "Prev", 0);
            geos_draw_button(wx + 260, wy + wh - 19, 54, 15, "Next", 0);
            geos_draw_button(wx + 320, wy + wh - 19, 50, 15, "Save", 0);
            geos_draw_button(wx + 376, wy + wh - 19, 54, 15, "Close", 0);
            geos_flush();
            redraw = 0;
        }

        geos_input_poll(&key, &click, &rclick);
        shift = (os_keyb_state(0x2A) || os_keyb_state(0x36)) ? 1 : 0;

        if (key == KEY_ESC) {
            if (dirty_doc) np_save_page(path, page, len);
            break;
        } else if (key == KEY_CTRL_A) {
            anchor = 0; cur = len; redraw = 1;
        } else if (key == KEY_CTRL_C || key == KEY_CTRL_X) {
            uint16_t s0 = (cur < anchor) ? cur : anchor;
            uint16_t s1 = (cur > anchor) ? cur : anchor;
            if (s0 == s1) { s0 = 0; s1 = len; }
            if (s1 > s0) {
                geos_scrap_write_text(s_np_buf + s0, (uint16_t)(s1 - s0));
                if (key == KEY_CTRL_X) {
                    anchor = s0; cur = s1;
                    np_delete_range(&len, &cur, &anchor);
                    dirty_doc = 1;
                    redraw = 1;
                }
            }
        } else if (key == KEY_CTRL_V) {
            char tmp[256];
            int rd = geos_scrap_read_text(tmp, sizeof(tmp));
            if (rd > 0) {
                int j;
                if (cur != anchor) np_delete_range(&len, &cur, &anchor);
                for (j = 0; j < rd && len + 1 < NP_BUF_MAX; j++) {
                    uint16_t k;
                    for (k = len + 1; k > cur; k--) s_np_buf[k] = s_np_buf[k - 1];
                    s_np_buf[cur++] = tmp[j];
                    len++;
                }
                anchor = cur;
                dirty_doc = 1;
                redraw = 1;
            }
        } else if (key == KEY_LEFT) {
            if (cur > 0) cur--;
            if (!shift) anchor = cur;
            redraw = 1;
        } else if (key == KEY_RIGHT) {
            if (cur < len) cur++;
            if (!shift) anchor = cur;
            redraw = 1;
        } else if (key == KEY_HOME) {
            cur = 0;
            if (!shift) anchor = cur;
            redraw = 1;
        } else if (key == KEY_END) {
            cur = len;
            if (!shift) anchor = cur;
            redraw = 1;
        } else if (key == KEY_PGDN) {
            if (dirty_doc) { np_save_page(path, page, len); dirty_doc = 0; }
            page = (uint8_t)((page + 1) % NP_MAX_PAGES);
            np_load_page(path, page, &len);
            cur = len; anchor = len;
            redraw = 1;
        } else if (key == KEY_PGUP) {
            if (dirty_doc) { np_save_page(path, page, len); dirty_doc = 0; }
            page = (page > 0) ? (uint8_t)(page - 1) : (NP_MAX_PAGES - 1);
            np_load_page(path, page, &len);
            cur = len; anchor = len;
            redraw = 1;
        } else if (key == KEY_BACKSPACE) {
            if (cur != anchor) {
                np_delete_range(&len, &cur, &anchor);
                dirty_doc = 1;
                redraw = 1;
            } else if (cur > 0) {
                uint16_t i;
                for (i = cur - 1; i < len; i++) s_np_buf[i] = s_np_buf[i + 1];
                cur--; len--; anchor = cur;
                dirty_doc = 1;
                redraw = 1;
            }
        } else if (key == KEY_DEL) {
            if (cur != anchor) {
                np_delete_range(&len, &cur, &anchor);
                dirty_doc = 1;
                redraw = 1;
            } else if (cur < len) {
                uint16_t i;
                for (i = cur; i < len; i++) s_np_buf[i] = s_np_buf[i + 1];
                len--;
                dirty_doc = 1;
                redraw = 1;
            }
        } else if (key == KEY_ENTER) {
            if (cur != anchor) np_delete_range(&len, &cur, &anchor);
            if (len + 1 < NP_BUF_MAX) {
                uint16_t i;
                for (i = len + 1; i > cur; i--) s_np_buf[i] = s_np_buf[i - 1];
                s_np_buf[cur++] = '\n';
                len++; anchor = cur;
                dirty_doc = 1;
                redraw = 1;
            }
        } else if (key >= 32 && key <= 126) {
            if (cur != anchor) np_delete_range(&len, &cur, &anchor);
            if (len + 1 < NP_BUF_MAX) {
                uint16_t i;
                for (i = len + 1; i > cur; i--) s_np_buf[i] = s_np_buf[i - 1];
                s_np_buf[cur++] = (char)key;
                len++; anchor = cur;
                dirty_doc = 1;
                redraw = 1;
            }
        }

        if (click || rclick) {
            int16_t mx = g_input.x, my = g_input.y;
            /* Click & drag inside text area to place caret / select text */
            if (click && pt_in(mx, my, wx + 8, wy + 18, ww - 16, wh - 44)) {
                cur = np_hit_char(wx + 10, wy + 20, ww - 20, wh - 48, s_np_buf, len, mx, my);
                anchor = cur;
                redraw = 1;
                while (g_input.has_hw_mouse && (g_input.buttons & 1)) {
                    uint16_t ncur;
                    geos_input_poll(0, 0, 0);
                    ncur = np_hit_char(wx + 10, wy + 20, ww - 20, wh - 48,
                                       s_np_buf, len, g_input.x, g_input.y);
                    if (ncur != cur) {
                        cur = ncur;
                        np_render_text(wx + 10, wy + 20, ww - 20, wh - 48, s_np_buf, len, cur, anchor);
                        geos_flush();
                    }
                }
                continue;
            }
            /* Close box [X] or Close button */
            if (click && (pt_in(mx, my, wx + 2, wy + 1, 14, 13) ||
                          pt_in(mx, my, wx + 376, wy + wh - 19, 54, 15))) {
                if (dirty_doc) np_save_page(path, page, len);
                break;
            }
            /* Dog-ear corner: left click = next page, right click = prev page */
            if (pt_in(mx, my, wx + 1, wy + wh - dog_sz - 3, dog_sz + 3, dog_sz + 3)) {
                if (dirty_doc) { np_save_page(path, page, len); dirty_doc = 0; }
                if (rclick) page = (page > 0) ? (uint8_t)(page - 1) : (NP_MAX_PAGES - 1);
                else        page = (uint8_t)((page + 1) % NP_MAX_PAGES);
                np_load_page(path, page, &len);
                cur = len; anchor = len;
                redraw = 1;
            } else if (click && pt_in(mx, my, wx + 32, wy + wh - 19, 76, 15)) {
                uint16_t s0 = (cur < anchor) ? cur : anchor;
                uint16_t s1 = (cur > anchor) ? cur : anchor;
                if (s0 == s1) { s0 = 0; s1 = len; }
                geos_scrap_write_text(s_np_buf + s0, (uint16_t)(s1 - s0));
                geos_dlg_alert("Scrap", "Copied text to TEXT.SCR", 0);
            } else if (click && pt_in(mx, my, wx + 114, wy + wh - 19, 80, 15)) {
                char tmp[256];
                int rd = geos_scrap_read_text(tmp, sizeof(tmp));
                if (rd > 0) {
                    int j;
                    if (cur != anchor) np_delete_range(&len, &cur, &anchor);
                    for (j = 0; j < rd && len + 1 < NP_BUF_MAX; j++) {
                        uint16_t k;
                        for (k = len + 1; k > cur; k--) s_np_buf[k] = s_np_buf[k - 1];
                        s_np_buf[cur++] = tmp[j];
                        len++;
                    }
                    anchor = cur;
                    dirty_doc = 1;
                    redraw = 1;
                }
            } else if (click && pt_in(mx, my, wx + 200, wy + wh - 19, 54, 15)) {
                if (dirty_doc) { np_save_page(path, page, len); dirty_doc = 0; }
                page = (page > 0) ? (uint8_t)(page - 1) : (NP_MAX_PAGES - 1);
                np_load_page(path, page, &len);
                cur = len; anchor = len;
                redraw = 1;
            } else if (click && pt_in(mx, my, wx + 260, wy + wh - 19, 54, 15)) {
                if (dirty_doc) { np_save_page(path, page, len); dirty_doc = 0; }
                page = (uint8_t)((page + 1) % NP_MAX_PAGES);
                np_load_page(path, page, &len);
                cur = len; anchor = len;
                redraw = 1;
            } else if (click && pt_in(mx, my, wx + 320, wy + wh - 19, 50, 15)) {
                np_save_page(path, page, len);
                dirty_doc = 0;
                redraw = 1;
            }
        }
    }

    geos_swap_restore(&sw);
}

/* =========================================================================
 * Desk Accessory 2: Classic 4-Function Calculator (Strict 8086 Math)
 * ========================================================================= */
/* Freestanding 32-bit unsigned multiply & divide (no __U4M/__U4D helpers) */
static uint32_t calc_u32_mul(uint32_t a, uint32_t b) {
    uint32_t res = 0;
    while (b) {
        if (b & 1UL) res += a;
        a <<= 1;
        b >>= 1;
    }
    return res;
}

static uint32_t calc_u32_div(uint32_t a, uint32_t b) {
    uint32_t q = 0, r = 0;
    int i;
    if (b == 0) return 0;
    for (i = 31; i >= 0; i--) {
        r <<= 1;
        if (a & 0x80000000UL) r |= 1UL;
        a <<= 1;
        q <<= 1;
        if (r >= b) {
            r -= b;
            q |= 1UL;
        }
    }
    return q;
}

static int32_t calc_apply(int32_t a, int32_t b, char op) {
    uint8_t neg = 0;
    uint32_t ua, ub, ur;

    if (op == '+') return a + b;
    if (op == '-') return a - b;

    if (a < 0) { ua = (uint32_t)(0 - a); neg ^= 1; } else ua = (uint32_t)a;
    if (b < 0) { ub = (uint32_t)(0 - b); neg ^= 1; } else ub = (uint32_t)b;

    if (op == '*') ur = calc_u32_mul(ua, ub);
    else if (op == '/') ur = (ub != 0) ? calc_u32_div(ua, ub) : 0;
    else return b;

    return neg ? (int32_t)(0 - ur) : (int32_t)ur;
}

void geos_da_calculator(void) {
    static const char *s_keys[20] = {
        "7", "8", "9", "/",
        "4", "5", "6", "*",
        "1", "2", "3", "-",
        "C", "0", "=", "+",
        "+/-", "CPY", "PST", "ESC"
    };
    geos_swap_t sw;
    int16_t wx = 216, wy = 24, ww = 208, wh = 152;
    int32_t acc = 0, cur = 0;
    char op = 0;
    uint8_t new_num = 1;
    uint8_t redraw = 1;
    char disp[20];

    geos_swap_save(&sw);

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0;
        char ch = 0;

        if (redraw) {
            int r, c;
            int16_t tw;
            draw_da_window(wx, wy, ww, wh, "Calculator");
            /* LCD readout box */
            geos_rect_fill(wx + 10, wy + 20, ww - 20, 18, PAT_WHITE);
            geos_rect_frame(wx + 10, wy + 20, ww - 20, 18, 0);
            g_i32_to_str(cur, disp);
            tw = geos_text_width(disp);
            geos_draw_text(wx + ww - 16 - tw, wy + 25, disp, 0);

            /* 5 rows x 4 cols of buttons */
            for (r = 0; r < 5; r++) {
                for (c = 0; c < 4; c++) {
                    int16_t bx = wx + 10 + c * 48;
                    int16_t by = wy + 44 + r * 20;
                    geos_draw_button(bx, by, 44, 17, s_keys[r * 4 + c], 0);
                }
            }
            geos_flush();
            redraw = 0;
        }

        geos_input_poll(&key, &click, 0);
        if (key == KEY_ESC) break;
        if (key == KEY_ENTER) ch = '=';
        else if (key == KEY_BACKSPACE) {
            cur = calc_apply(cur, 10, '/');
            redraw = 1;
        } else if (key >= 32 && key <= 126) {
            ch = (char)key;
        }

        if (click) {
            int16_t mx = g_input.x, my = g_input.y;
            int r, c;
            if (pt_in(mx, my, wx + 2, wy + 1, 14, 13)) break;
            for (r = 0; r < 5; r++) {
                for (c = 0; c < 4; c++) {
                    int16_t bx = wx + 10 + c * 48;
                    int16_t by = wy + 44 + r * 20;
                    if (pt_in(mx, my, bx, by, 44, 17)) {
                        int idx = r * 4 + c;
                        if (idx == 16) { cur = 0 - cur; redraw = 1; }
                        else if (idx == 17) {
                            g_i32_to_str(cur, disp);
                            geos_scrap_write_text(disp, g_strlen(disp));
                            geos_dlg_alert("Calculator", "Copied value to TEXT.SCR", disp);
                        } else if (idx == 18) {
                            char tmp[24];
                            if (geos_scrap_read_text(tmp, sizeof(tmp)) > 0) {
                                int32_t v = 0;
                                uint8_t neg = 0;
                                const char *p = tmp;
                                if (*p == '-') { neg = 1; p++; }
                                while (*p >= '0' && *p <= '9') {
                                    v = calc_apply(v, 10, '*') + (*p - '0');
                                    p++;
                                }
                                cur = neg ? (0 - v) : v;
                                new_num = 1;
                                redraw = 1;
                            }
                        } else if (idx == 19) {
                            ch = 'Q';
                        } else {
                            ch = s_keys[idx][0];
                        }
                    }
                }
            }
        }

        if (ch == 'Q' || ch == 'q') break;
        if (ch >= '0' && ch <= '9') {
            if (new_num) { cur = (int32_t)(ch - '0'); new_num = 0; }
            else {
                int32_t next = calc_apply(cur, 10, '*') + (int32_t)(ch - '0');
                cur = next;
            }
            redraw = 1;
        } else if (ch == 'C' || ch == 'c') {
            acc = 0; cur = 0; op = 0; new_num = 1;
            redraw = 1;
        } else if (ch == '+' || ch == '-' || ch == '*' || ch == '/') {
            if (op && !new_num) cur = calc_apply(acc, cur, op);
            acc = cur;
            op = ch;
            new_num = 1;
            redraw = 1;
        } else if (ch == '=') {
            if (op) {
                cur = calc_apply(acc, cur, op);
                op = 0;
            }
            new_num = 1;
            redraw = 1;
        }
    }

    geos_swap_restore(&sw);
}

/* =========================================================================
 * Desk Accessory 3: System Info & Live Clock
 * ========================================================================= */
void geos_da_sysinfo(void) {
    geos_swap_t sw;
    int16_t wx = 130, wy = 26, ww = 380, wh = 148;
    uint32_t last_tick = 0;
    uint8_t redraw = 1;

    geos_swap_save(&sw);

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0;
        uint32_t now = geos_get_ticks();

        if (now - last_tick >= 18) {
            last_tick = now;
            redraw = 1;
        }

        if (redraw) {
            char line[80], num[16], num2[16];
            uint16_t ram_kb = os_mem_avail() >> 6;
            uint16_t ems_free = os_ems_avail();
            uint16_t ems_tot  = os_ems_total();
            char scrap_dir[40];

            draw_da_window(wx, wy, ww, wh, "hobbyOS GEOS - System Info");

            g_strcpy(line, "CPU:   ");
            g_strcat(line, os_cpu_name(os_cpu_type()));
            if (os_fpu_present()) g_strcat(line, " + 8087 FPU");
            geos_draw_text_clip(wx + 14, wy + 22, ww - 28, line, 0);

            g_strcpy(line, "Video: ");
            if (g_video_mode == GEOS_VID_VGA) g_strcat(line, "VGA Mode 12h (640x200 2xH)");
            else                              g_strcat(line, "CGA Mode 06h (640x200 1:1)");
            geos_draw_text_clip(wx + 14, wy + 35, ww - 28, line, 0);

            g_strcpy(line, "Conv RAM Free: ");
            g_u16_to_str(ram_kb, num);
            g_strcat(line, num);
            g_strcat(line, " KB");
            geos_draw_text_clip(wx + 14, wy + 48, ww - 28, line, 0);

            if (ems_tot > 0) {
                g_strcpy(line, "Lo-tech EMS:   ");
                g_u16_to_str((uint16_t)(ems_free << 4), num);
                g_u16_to_str((uint16_t)(ems_tot << 4), num2);
                g_strcat(line, num);
                g_strcat(line, " / ");
                g_strcat(line, num2);
                g_strcat(line, " KB free");
            } else {
                uint16_t xms_free = os_xms_avail();
                uint16_t xms_tot  = os_xms_total();
                g_strcpy(line, "XMS 2.0 Ext:   ");
                g_u16_to_str(xms_free, num);
                g_u16_to_str(xms_tot, num2);
                g_strcat(line, num);
                g_strcat(line, " / ");
                g_strcat(line, num2);
                g_strcat(line, " KB free");
            }
            geos_draw_text_clip(wx + 14, wy + 61, ww - 28, line, 0);

            geos_scrap_get_dir(scrap_dir, sizeof(scrap_dir));
            g_strcpy(line, "Scrap Store:   ");
            g_strcat(line, scrap_dir);
            geos_draw_text_clip(wx + 14, wy + 74, ww - 28, line, 0);

            g_strcpy(line, "DA Swap Mode:  ");
            if (sw.mode == 1)      g_strcat(line, "Lo-tech EMS (16 KB instant)");
            else if (sw.mode == 2) g_strcat(line, "XMS 2.0 Extended (16 KB)");
            else if (sw.mode == 3) g_strcat(line, "Conventional MCB (16 KB)");
            else                   g_strcat(line, "Disk Swap File");
            geos_draw_text_clip(wx + 14, wy + 87, ww - 28, line, 0);

            g_strcpy(line, "BIOS Ticks:    ");
            g_u32_to_str(now, num);
            g_strcat(line, num);
            g_strcat(line, " (18.2 Hz)");
            geos_draw_text_clip(wx + 14, wy + 100, ww - 28, line, 0);

            geos_draw_button(wx + (ww - 64) / 2, wy + wh - 22, 64, 15, "OK", 1);
            geos_flush();
            redraw = 0;
        }

        geos_input_poll(&key, &click, 0);
        if (key == KEY_ESC || key == KEY_ENTER || key == ' ') break;
        if (click && (pt_in(g_input.x, g_input.y, wx + 2, wy + 1, 14, 13) ||
                      pt_in(g_input.x, g_input.y, wx + (ww - 64) / 2, wy + wh - 22, 64, 15))) {
            break;
        }
    }

    geos_swap_restore(&sw);
}

/* =========================================================================
 * Desk Accessory 4: Quick Text / Scrap Viewer
 * ========================================================================= */
static char s_view_buf[2048];

void geos_da_view_text(const char *path) {
    geos_swap_t sw;
    int16_t wx = 60, wy = 18, ww = 520, wh = 166;
    uint16_t rd;
    uint16_t top_line = 0;
    uint8_t redraw = 1;

    g_memset(s_view_buf, 0, sizeof(s_view_buf));
    rd = os_file_read(path, (void __far *)s_view_buf, sizeof(s_view_buf) - 1);
    s_view_buf[rd] = '\0';

    geos_swap_save(&sw);

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0;

        if (redraw) {
            const char *p = s_view_buf;
            uint16_t cur_line = 0;
            int16_t cy = wy + 20;

            draw_da_window(wx, wy, ww, wh, path);
            while (*p && cur_line < top_line) {
                if (*p == '\n') cur_line++;
                p++;
            }
            while (*p && cy + 9 <= wy + wh - 26) {
                char lbuf[96];
                uint16_t n = 0;
                while (*p && *p != '\n' && *p != '\r' && n < 90) {
                    lbuf[n++] = (*p == '\t') ? ' ' : *p;
                    p++;
                }
                lbuf[n] = '\0';
                if (*p == '\r') p++;
                if (*p == '\n') p++;
                geos_draw_text_clip(wx + 8, cy, ww - 16, lbuf, 0);
                cy += 10;
            }

            geos_hline(wx + 1, wy + wh - 22, ww - 2, 0);
            geos_draw_button(wx + 12,  wy + wh - 19, 54, 15, "Up", 0);
            geos_draw_button(wx + 72,  wy + wh - 19, 54, 15, "Down", 0);
            geos_draw_button(wx + 132, wy + wh - 19, 78, 15, "Copy Scrap", 0);
            geos_draw_button(wx + ww - 68, wy + wh - 19, 58, 15, "Close", 1);
            geos_flush();
            redraw = 0;
        }

        geos_input_poll(&key, &click, 0);
        if (key == KEY_ESC || key == 'q' || key == 'Q') break;
        if (key == KEY_UP || key == KEY_PGUP) {
            if (top_line > 0) { top_line = (top_line > 5) ? (top_line - 5) : 0; redraw = 1; }
        } else if (key == KEY_DOWN || key == KEY_PGDN || key == ' ') {
            top_line += 5;
            redraw = 1;
        }
        if (click) {
            int16_t mx = g_input.x, my = g_input.y;
            if (pt_in(mx, my, wx + 2, wy + 1, 14, 13) ||
                pt_in(mx, my, wx + ww - 68, wy + wh - 19, 58, 15)) break;
            if (pt_in(mx, my, wx + 12, wy + wh - 19, 54, 15)) {
                if (top_line > 0) { top_line = (top_line > 5) ? (top_line - 5) : 0; redraw = 1; }
            } else if (pt_in(mx, my, wx + 72, wy + wh - 19, 54, 15)) {
                top_line += 5; redraw = 1;
            } else if (pt_in(mx, my, wx + 132, wy + wh - 19, 78, 15)) {
                uint16_t clen = (rd > 512) ? 512 : rd;
                geos_scrap_write_text(s_view_buf, clen);
                geos_dlg_alert("Scrap", "Copied file excerpt to TEXT.SCR", 0);
            }
        }
    }

    geos_swap_restore(&sw);
}
