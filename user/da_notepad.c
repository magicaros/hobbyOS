/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS GEOS Desk Accessory: Note Pad (/GEOS/DA/NOTEPAD.DA)
 * Standalone VLIR multi-page Note Pad running over the resident INT 0x60 API.
 */

#include "geos_api.h"

static const geos_api_t __far *g_api = 0;

static uint16_t s_len(const char *s) { uint16_t n = 0; while (s[n]) n++; return n; }
static void s_cpy(char *d, const char *s) { while ((*d++ = *s++) != 0) {} }
static void s_ncpy(char *d, const char *s, uint16_t m) {
    uint16_t i = 0;
    if (!m) return;
    while (i + 1 < m && s[i]) { d[i] = s[i]; i++; }
    d[i] = '\0';
}
static void s_cat(char *d, const char *s) { while (*d) d++; while ((*d++ = *s++) != 0) {} }
static void s_zero(void *p, uint16_t n) { uint8_t *b = (uint8_t *)p; while (n--) *b++ = 0; }
static void u16_str(uint16_t v, char *o) {
    char t[8]; uint16_t n = 0;
    if (!v) { o[0] = '0'; o[1] = '\0'; return; }
    while (v) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n) *o++ = t[--n];
    *o = '\0';
}
static int pt_in(int16_t px, int16_t py, int16_t x, int16_t y, int16_t w, int16_t h) {
    return (px >= x && px < x + w && py >= y && py < y + h);
}

static void draw_dog_ear(int16_t x, int16_t y, int16_t sz) {
    int16_t i;
    g_api->rect_fill(x, y, sz, sz, PAT_WHITE);
    g_api->hline(x, y, sz, 0);
    g_api->vline(x + sz - 1, y, sz, 0);
    for (i = 0; i < sz; i++) {
        g_api->putpixel(x + i, y + i, 0);
        if (i + 1 < sz) g_api->hline(x, y + i + 1, i + 1, 0);
    }
    g_api->hline(x + sz - 8, y + 4, 5, 0);
    g_api->vline(x + sz - 6, y + 2, 5, 0);
}

static void draw_da_window(int16_t x, int16_t y, int16_t w, int16_t h, const char *title) {
    g_api->rect_shadow(x, y, w, h, PAT_WHITE);
    g_api->rect_fill(x + 1, y + 1, w - 2, 13, PAT_BLACK);
    g_api->rect_fill(x + 4, y + 3, 9, 9, PAT_WHITE);
    g_api->putpixel(x + 6, y + 5, 0); g_api->putpixel(x + 10, y + 5, 0);
    g_api->putpixel(x + 7, y + 6, 0); g_api->putpixel(x + 9, y + 6, 0);
    g_api->putpixel(x + 8, y + 7, 0);
    g_api->putpixel(x + 7, y + 8, 0); g_api->putpixel(x + 9, y + 8, 0);
    g_api->putpixel(x + 6, y + 9, 0); g_api->putpixel(x + 10, y + 9, 0);
    g_api->draw_text_clip(x + 18, y + 4, w - 24, title, 1);
}

#define NP_BUF_MAX   512
#define NP_MAX_PAGES 16

static char s_np_buf[NP_BUF_MAX];

static void np_load_page(const char *path, uint8_t page, uint16_t *out_len) {
    int rd;
    s_zero(s_np_buf, sizeof(s_np_buf));
    rd = g_api->vlir_read_record(path, page, (void __far *)s_np_buf, NP_BUF_MAX - 1);
    if (rd < 0) rd = 0;
    s_np_buf[rd] = '\0';
    *out_len = (uint16_t)rd;
}

static void np_save_page(const char *path, uint8_t page, uint16_t len) {
    g_api->vlir_write_record(path, page, (const void __far *)s_np_buf, len);
}

static void np_delete_range(uint16_t *len, uint16_t *cur, uint16_t *anchor) {
    uint16_t s0 = (*cur < *anchor) ? *cur : *anchor;
    uint16_t s1 = (*cur > *anchor) ? *cur : *anchor;
    uint16_t diff = s1 - s0;
    uint16_t i;
    if (diff == 0) return;
    for (i = s0; i + diff <= *len; i++) s_np_buf[i] = s_np_buf[i + diff];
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
            cx = x; cy += GEOS_FONT_H + 1;
            continue;
        }
        {
            int16_t cw = g_api->char_width(c);
            if (cx + cw > x + w) {
                if (my < cy + GEOS_FONT_H + 1) return i;
                cx = x; cy += GEOS_FONT_H + 1;
            }
            if (my >= cy && my < cy + GEOS_FONT_H + 1 && mx < cx + (cw >> 1)) return i;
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

    g_api->rect_fill(x - 2, y - 2, w + 4, h + 4, PAT_WHITE);
    for (i = 0; i < len && cy + GEOS_FONT_H <= y + h; i++) {
        char c = txt[i];
        if (i == cur) { caret_x = cx; caret_y = cy; }
        if (c == '\n' || c == '\r') {
            cx = x; cy += GEOS_FONT_H + 1;
            continue;
        }
        {
            char tmp[2];
            int16_t cw;
            tmp[0] = c; tmp[1] = '\0';
            cw = g_api->char_width(c);
            if (cx + cw > x + w) {
                cx = x; cy += GEOS_FONT_H + 1;
                if (cy + GEOS_FONT_H > y + h) break;
                if (i == cur) { caret_x = cx; caret_y = cy; }
            }
            if (i >= s0 && i < s1) {
                g_api->rect_fill(cx, cy - 1, cw, GEOS_FONT_H + 1, PAT_BLACK);
                g_api->draw_text(cx, cy, tmp, 1);
            } else {
                g_api->draw_text(cx, cy, tmp, 0);
            }
            cx += cw;
        }
    }
    if (cur == len) { caret_x = cx; caret_y = cy; }
    if (s0 == s1 && caret_y + 8 <= y + h && caret_x + 2 <= x + w) {
        g_api->vline(caret_x, caret_y, 8, 0);
    }
}

void app_main(void) {
    const char *args = os_get_args();
    char path[64];
    uint8_t page = 0, dirty_doc = 0, redraw = 1;
    uint16_t len = 0, cur = 0, anchor = 0;
    int16_t wx = 100, wy = 20, ww = 440, wh = 160, dog_sz = 18;

    g_api = geos_api_connect();
    if (!g_api) {
        os_puts("NOTEPAD.DA requires hobbyOS GEOS.\n");
        os_exit(1);
    }

#ifdef GEOS_SELF_TEST
    if (args && args[0] == '/' && (args[1] == 't' || args[1] == 'T')) {
        draw_da_window(wx, wy, ww, wh, "Note Pad [Self-Test]");
        g_api->flush();
        g_api->app_exit(0);
    }
#endif

    if (args && args[0]) {
        s_ncpy(path, args, sizeof(path));
    } else {
        const geos_session_t __far *sess = g_api->get_session();
        uint16_t i = 0;
        while (i + 1 < sizeof(path) && sess->geos_root[i]) { path[i] = sess->geos_root[i]; i++; }
        path[i] = '\0';
        os_mkdir(path);
        s_cat(path, "/NOTEPAD.VLR");
    }

    if (os_file_size(path) < VLIR_HDR_SIZE) {
        g_api->vlir_create(path, VLIR_TYPE_NOTE, "hobbyOS", "GEOS Multi-Page Note Pad",
                           g_api->get_icon(ICON_VLIR));
        s_cpy(s_np_buf, "Welcome to hobbyOS GEOS Note Pad!\n"
                        "Stored as a 127-record VLIR container.\n"
                        "Click the dog-eared corner to flip pages,\n"
                        "or use Ctrl+C / Ctrl+V with TEXT.SCR.");
        g_api->vlir_write_record(path, 0, (const void __far *)s_np_buf, s_len(s_np_buf));
    }

    np_load_page(path, page, &len);
    cur = len; anchor = len;
    g_api->cursor_show();

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0, rclick = 0, btns = 0, shift;
        int16_t mx = 0, my = 0;

        if (redraw) {
            char title[64], num[8];
            s_cpy(title, "Note Pad [VLIR] - Page ");
            u16_str((uint16_t)(page + 1), num);
            s_cat(title, num); s_cat(title, "/16");
            if (dirty_doc) s_cat(title, " *");

            draw_da_window(wx, wy, ww, wh, title);
            np_render_text(wx + 10, wy + 20, ww - 20, wh - 48, s_np_buf, len, cur, anchor);
            g_api->hline(wx + 1, wy + wh - 22, ww - 2, 0);
            draw_dog_ear(wx + 2, wy + wh - dog_sz - 2, dog_sz);
            g_api->draw_button(wx + 32,  wy + wh - 19, 76, 15, "Copy Scrap", 0);
            g_api->draw_button(wx + 114, wy + wh - 19, 80, 15, "Paste Scrap", 0);
            g_api->draw_button(wx + 200, wy + wh - 19, 54, 15, "Prev", 0);
            g_api->draw_button(wx + 260, wy + wh - 19, 54, 15, "Next", 0);
            g_api->draw_button(wx + 320, wy + wh - 19, 50, 15, "Save", 0);
            g_api->draw_button(wx + 376, wy + wh - 19, 54, 15, "Close", 0);
            g_api->flush();
            redraw = 0;
        }

        g_api->input_poll(&key, &click, &rclick, &mx, &my, &btns);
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
                g_api->scrap_write_text(s_np_buf + s0, (uint16_t)(s1 - s0));
                if (key == KEY_CTRL_X) {
                    anchor = s0; cur = s1;
                    np_delete_range(&len, &cur, &anchor);
                    dirty_doc = 1; redraw = 1;
                }
            }
        } else if (key == KEY_CTRL_V) {
            char tmp[256];
            int rd = g_api->scrap_read_text(tmp, sizeof(tmp));
            if (rd > 0) {
                int j;
                if (cur != anchor) np_delete_range(&len, &cur, &anchor);
                for (j = 0; j < rd && len + 1 < NP_BUF_MAX; j++) {
                    uint16_t k;
                    for (k = len + 1; k > cur; k--) s_np_buf[k] = s_np_buf[k - 1];
                    s_np_buf[cur++] = tmp[j]; len++;
                }
                anchor = cur; dirty_doc = 1; redraw = 1;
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
            cur = 0; if (!shift) anchor = cur; redraw = 1;
        } else if (key == KEY_END) {
            cur = len; if (!shift) anchor = cur; redraw = 1;
        } else if (key == KEY_PGDN) {
            if (dirty_doc) { np_save_page(path, page, len); dirty_doc = 0; }
            page = (uint8_t)((page + 1) % NP_MAX_PAGES);
            np_load_page(path, page, &len);
            cur = len; anchor = len; redraw = 1;
        } else if (key == KEY_PGUP) {
            if (dirty_doc) { np_save_page(path, page, len); dirty_doc = 0; }
            page = (page > 0) ? (uint8_t)(page - 1) : (NP_MAX_PAGES - 1);
            np_load_page(path, page, &len);
            cur = len; anchor = len; redraw = 1;
        } else if (key == KEY_BACKSPACE) {
            if (cur != anchor) { np_delete_range(&len, &cur, &anchor); dirty_doc = 1; redraw = 1; }
            else if (cur > 0) {
                uint16_t i;
                for (i = cur - 1; i < len; i++) s_np_buf[i] = s_np_buf[i + 1];
                cur--; len--; anchor = cur; dirty_doc = 1; redraw = 1;
            }
        } else if (key == KEY_DEL) {
            if (cur != anchor) { np_delete_range(&len, &cur, &anchor); dirty_doc = 1; redraw = 1; }
            else if (cur < len) {
                uint16_t i;
                for (i = cur; i < len; i++) s_np_buf[i] = s_np_buf[i + 1];
                len--; dirty_doc = 1; redraw = 1;
            }
        } else if (key == KEY_ENTER) {
            if (cur != anchor) np_delete_range(&len, &cur, &anchor);
            if (len + 1 < NP_BUF_MAX) {
                uint16_t i;
                for (i = len + 1; i > cur; i--) s_np_buf[i] = s_np_buf[i - 1];
                s_np_buf[cur++] = '\n'; len++; anchor = cur; dirty_doc = 1; redraw = 1;
            }
        } else if (key >= 32 && key <= 126) {
            if (cur != anchor) np_delete_range(&len, &cur, &anchor);
            if (len + 1 < NP_BUF_MAX) {
                uint16_t i;
                for (i = len + 1; i > cur; i--) s_np_buf[i] = s_np_buf[i - 1];
                s_np_buf[cur++] = (char)key; len++; anchor = cur; dirty_doc = 1; redraw = 1;
            }
        }

        if (click || rclick) {
            if (click && pt_in(mx, my, wx + 8, wy + 18, ww - 16, wh - 44)) {
                cur = np_hit_char(wx + 10, wy + 20, ww - 20, wh - 48, s_np_buf, len, mx, my);
                anchor = cur; redraw = 1;
                while (g_api->has_hw_mouse && (btns & 1)) {
                    uint16_t ncur;
                    g_api->input_poll(0, 0, 0, &mx, &my, &btns);
                    ncur = np_hit_char(wx + 10, wy + 20, ww - 20, wh - 48, s_np_buf, len, mx, my);
                    if (ncur != cur) {
                        cur = ncur;
                        np_render_text(wx + 10, wy + 20, ww - 20, wh - 48, s_np_buf, len, cur, anchor);
                        g_api->flush();
                    }
                }
                continue;
            }
            if (click && (pt_in(mx, my, wx + 2, wy + 1, 14, 13) ||
                          pt_in(mx, my, wx + 376, wy + wh - 19, 54, 15))) {
                if (dirty_doc) np_save_page(path, page, len);
                break;
            }
            if (pt_in(mx, my, wx + 1, wy + wh - dog_sz - 3, dog_sz + 3, dog_sz + 3)) {
                if (dirty_doc) { np_save_page(path, page, len); dirty_doc = 0; }
                if (rclick) page = (page > 0) ? (uint8_t)(page - 1) : (NP_MAX_PAGES - 1);
                else        page = (uint8_t)((page + 1) % NP_MAX_PAGES);
                np_load_page(path, page, &len);
                cur = len; anchor = len; redraw = 1;
            } else if (click && pt_in(mx, my, wx + 32, wy + wh - 19, 76, 15)) {
                uint16_t s0 = (cur < anchor) ? cur : anchor;
                uint16_t s1 = (cur > anchor) ? cur : anchor;
                if (s0 == s1) { s0 = 0; s1 = len; }
                g_api->scrap_write_text(s_np_buf + s0, (uint16_t)(s1 - s0));
                g_api->dlg_alert("Scrap", "Copied text to TEXT.SCR", 0);
            } else if (click && pt_in(mx, my, wx + 114, wy + wh - 19, 80, 15)) {
                char tmp[256];
                int rd = g_api->scrap_read_text(tmp, sizeof(tmp));
                if (rd > 0) {
                    int j;
                    if (cur != anchor) np_delete_range(&len, &cur, &anchor);
                    for (j = 0; j < rd && len + 1 < NP_BUF_MAX; j++) {
                        uint16_t k;
                        for (k = len + 1; k > cur; k--) s_np_buf[k] = s_np_buf[k - 1];
                        s_np_buf[cur++] = tmp[j]; len++;
                    }
                    anchor = cur; dirty_doc = 1; redraw = 1;
                }
            } else if (click && pt_in(mx, my, wx + 200, wy + wh - 19, 54, 15)) {
                if (dirty_doc) { np_save_page(path, page, len); dirty_doc = 0; }
                page = (page > 0) ? (uint8_t)(page - 1) : (NP_MAX_PAGES - 1);
                np_load_page(path, page, &len);
                cur = len; anchor = len; redraw = 1;
            } else if (click && pt_in(mx, my, wx + 260, wy + wh - 19, 54, 15)) {
                if (dirty_doc) { np_save_page(path, page, len); dirty_doc = 0; }
                page = (uint8_t)((page + 1) % NP_MAX_PAGES);
                np_load_page(path, page, &len);
                cur = len; anchor = len; redraw = 1;
            } else if (click && pt_in(mx, my, wx + 320, wy + wh - 19, 50, 15)) {
                np_save_page(path, page, len);
                dirty_doc = 0; redraw = 1;
            }
        }
    }

    g_api->app_exit(0);
}
