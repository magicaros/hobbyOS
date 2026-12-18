/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS GEOS Desk Accessory: Calculator (/GEOS/DA/CALC.DA)
 * Classic 4-function desk calculator with TEXT.SCR Copy/Paste over INT 0x60.
 */

#include "geos_api.h"

static const geos_api_t __far *g_api = 0;

static uint16_t s_len(const char *s) { uint16_t n = 0; while (s[n]) n++; return n; }
static int pt_in(int16_t px, int16_t py, int16_t x, int16_t y, int16_t w, int16_t h) {
    return (px >= x && px < x + w && py >= y && py < y + h);
}

static uint32_t calc_u32_mul(uint32_t a, uint32_t b) {
    uint32_t res = 0;
    while (b) {
        if (b & 1UL) res += a;
        a <<= 1;
        b >>= 1;
    }
    return res;
}

static uint32_t calc_u32_div(uint32_t a, uint32_t b, uint32_t *out_rem) {
    uint32_t q = 0, r = 0;
    int i;
    if (b == 0) { if (out_rem) *out_rem = 0; return 0; }
    for (i = 31; i >= 0; i--) {
        r <<= 1;
        if (a & 0x80000000UL) r |= 1UL;
        a <<= 1;
        q <<= 1;
        if (r >= b) { r -= b; q |= 1UL; }
    }
    if (out_rem) *out_rem = r;
    return q;
}

static void i32_str(int32_t v, char *out) {
    uint32_t uv;
    char tmp[14];
    uint16_t n = 0;
    char *p = out;
    if (v < 0) { *p++ = '-'; uv = (uint32_t)(0 - v); }
    else uv = (uint32_t)v;
    if (uv == 0UL) { *p++ = '0'; *p = '\0'; return; }
    while (uv > 0UL) {
        uint32_t rem;
        uv = calc_u32_div(uv, 10UL, &rem);
        tmp[n++] = (char)('0' + (uint8_t)rem);
    }
    while (n) *p++ = tmp[--n];
    *p = '\0';
}

static int32_t calc_apply(int32_t a, int32_t b, char op) {
    uint8_t neg = 0;
    uint32_t ua, ub, ur;

    if (op == '+') return a + b;
    if (op == '-') return a - b;
    if (a < 0) { ua = (uint32_t)(0 - a); neg ^= 1; } else ua = (uint32_t)a;
    if (b < 0) { ub = (uint32_t)(0 - b); neg ^= 1; } else ub = (uint32_t)b;
    if (op == '*') ur = calc_u32_mul(ua, ub);
    else if (op == '/') ur = (ub != 0) ? calc_u32_div(ua, ub, 0) : 0;
    else return b;
    return neg ? (int32_t)(0 - ur) : (int32_t)ur;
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

void app_main(void) {
    static const char *s_keys[20] = {
        "7", "8", "9", "/",
        "4", "5", "6", "*",
        "1", "2", "3", "-",
        "C", "0", "=", "+",
        "+/-", "CPY", "PST", "ESC"
    };
    const char *args = os_get_args();
    int16_t wx = 216, wy = 24, ww = 208, wh = 152;
    int32_t acc = 0, cur = 0;
    char op = 0;
    uint8_t new_num = 1, redraw = 1;
    char disp[20];

    g_api = geos_api_connect();
    if (!g_api) {
        os_puts("CALC.DA requires hobbyOS GEOS.\n");
        os_exit(1);
    }

#ifdef GEOS_SELF_TEST
    if (args && args[0] == '/' && (args[1] == 't' || args[1] == 'T')) {
        if (calc_apply(123, 456, '+') != 579L || calc_apply(12, 34, '*') != 408L) {
            g_api->app_exit(1);
        }
        draw_da_window(wx, wy, ww, wh, "Calculator");
        g_api->flush();
        g_api->app_exit(0);
    }
#else
    (void)args;
#endif

    g_api->cursor_show();

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0, rclick = 0, btns = 0;
        int16_t mx = 0, my = 0;
        char ch = 0;

        if (redraw) {
            int r, c;
            int16_t tw;
            draw_da_window(wx, wy, ww, wh, "Calculator");
            g_api->rect_fill(wx + 10, wy + 20, ww - 20, 18, PAT_WHITE);
            g_api->rect_frame(wx + 10, wy + 20, ww - 20, 18, 0);
            i32_str(cur, disp);
            tw = g_api->text_width(disp);
            g_api->draw_text(wx + ww - 16 - tw, wy + 25, disp, 0);

            for (r = 0; r < 5; r++) {
                for (c = 0; c < 4; c++) {
                    g_api->draw_button(wx + 10 + c * 48, wy + 44 + r * 20,
                                       44, 17, s_keys[r * 4 + c], 0);
                }
            }
            g_api->flush();
            redraw = 0;
        }

        g_api->input_poll(&key, &click, &rclick, &mx, &my, &btns);
        if (key == KEY_ESC) break;
        if (key == KEY_ENTER) ch = '=';
        else if (key == KEY_BACKSPACE) { cur = calc_apply(cur, 10, '/'); redraw = 1; }
        else if (key >= 32 && key <= 126) ch = (char)key;

        if (click) {
            int r, c;
            if (pt_in(mx, my, wx + 2, wy + 1, 14, 13)) break;
            for (r = 0; r < 5; r++) {
                for (c = 0; c < 4; c++) {
                    if (pt_in(mx, my, wx + 10 + c * 48, wy + 44 + r * 20, 44, 17)) {
                        int idx = r * 4 + c;
                        if (idx == 16) { cur = 0 - cur; redraw = 1; }
                        else if (idx == 17) {
                            i32_str(cur, disp);
                            g_api->scrap_write_text(disp, s_len(disp));
                            g_api->dlg_alert("Calculator", "Copied value to TEXT.SCR", disp);
                        } else if (idx == 18) {
                            char tmp[24];
                            if (g_api->scrap_read_text(tmp, sizeof(tmp)) > 0) {
                                int32_t v = 0;
                                uint8_t neg = 0;
                                const char *p = tmp;
                                if (*p == '-') { neg = 1; p++; }
                                while (*p >= '0' && *p <= '9') {
                                    v = calc_apply(v, 10, '*') + (*p - '0');
                                    p++;
                                }
                                cur = neg ? (0 - v) : v;
                                new_num = 1; redraw = 1;
                            }
                        } else if (idx == 19) ch = 'Q';
                        else ch = s_keys[idx][0];
                    }
                }
            }
        }

        if (ch == 'Q' || ch == 'q') break;
        if (ch >= '0' && ch <= '9') {
            if (new_num) { cur = (int32_t)(ch - '0'); new_num = 0; }
            else cur = calc_apply(cur, 10, '*') + (int32_t)(ch - '0');
            redraw = 1;
        } else if (ch == 'C' || ch == 'c') {
            acc = 0; cur = 0; op = 0; new_num = 1; redraw = 1;
        } else if (ch == '+' || ch == '-' || ch == '*' || ch == '/') {
            if (op && !new_num) cur = calc_apply(acc, cur, op);
            acc = cur; op = ch; new_num = 1; redraw = 1;
        } else if (ch == '=') {
            if (op) { cur = calc_apply(acc, cur, op); op = 0; }
            new_num = 1; redraw = 1;
        }
    }

    g_api->app_exit(0);
}
