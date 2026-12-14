/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS GEOS Built-In Quick Text Viewer (Swap-on-Demand).
 * Standalone Desk Accessories (Note Pad, Calculator, System Info, etc.)
 * are dynamically auto-discovered from /GEOS/DA/*.DA.
 */

#include "geos.h"

static int pt_in(int16_t px, int16_t py, int16_t x, int16_t y, int16_t w, int16_t h) {
    return (px >= x && px < x + w && py >= y && py < y + h);
}

static void draw_da_window(int16_t x, int16_t y, int16_t w, int16_t h, const char *title) {
    geos_rect_shadow(x, y, w, h, PAT_WHITE);
    geos_rect_fill(x + 1, y + 1, w - 2, 13, PAT_BLACK);
    geos_rect_fill(x + 4, y + 3, 9, 9, PAT_WHITE);
    geos_putpixel(x + 6, y + 5, 0); geos_putpixel(x + 10, y + 5, 0);
    geos_putpixel(x + 7, y + 6, 0); geos_putpixel(x + 9, y + 6, 0);
    geos_putpixel(x + 8, y + 7, 0);
    geos_putpixel(x + 7, y + 8, 0); geos_putpixel(x + 9, y + 8, 0);
    geos_putpixel(x + 6, y + 9, 0); geos_putpixel(x + 10, y + 9, 0);
    geos_draw_text_clip(x + 18, y + 4, w - 24, title, 1);
}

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
