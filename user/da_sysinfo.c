/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS GEOS Desk Accessory: System Info (/GEOS/DA/SYSINFO.DA)
 * Live CPU/Video/RAM/EMS/XMS/Scrap/Clock readout over INT 0x60.
 */

#include "geos_api.h"

static const geos_api_t __far *g_api = 0;

static void s_cpy(char *d, const char *s) { while ((*d++ = *s++) != 0) {} }
static void s_cat(char *d, const char *s) { while (*d) d++; while ((*d++ = *s++) != 0) {} }
static int pt_in(int16_t px, int16_t py, int16_t x, int16_t y, int16_t w, int16_t h) {
    return (px >= x && px < x + w && py >= y && py < y + h);
}
static void u16_str(uint16_t v, char *o) {
    char t[8]; uint16_t n = 0;
    if (!v) { o[0] = '0'; o[1] = '\0'; return; }
    while (v) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n) *o++ = t[--n];
    *o = '\0';
}
static uint32_t u32_div10(uint32_t v, uint16_t *rem) {
    uint16_t hi = (uint16_t)(v >> 16), lo = (uint16_t)(v & 0xFFFF);
    uint16_t qhi = hi / 10, rhi = hi % 10;
    uint16_t pq = rhi * 6553, pr = rhi * 6;
    uint16_t lq = lo / 10, lr = lo % 10;
    uint16_t sr = pr + lr;
    *rem = sr % 10;
    return ((uint32_t)qhi << 16) | (uint32_t)(pq + lq + (sr / 10));
}
static void u32_str(uint32_t v, char *o) {
    char t[14]; uint16_t n = 0, rem;
    if (!v) { o[0] = '0'; o[1] = '\0'; return; }
    while (v) { v = u32_div10(v, &rem); t[n++] = (char)('0' + rem); }
    while (n) *o++ = t[--n];
    *o = '\0';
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
    const char *args = os_get_args();
    int16_t wx = 130, wy = 26, ww = 380, wh = 148;
    uint32_t last_tick = 0;
    uint8_t redraw = 1;

    g_api = geos_api_connect();
    if (!g_api) {
        os_puts("SYSINFO.DA requires hobbyOS GEOS.\n");
        os_exit(1);
    }

#ifdef GEOS_SELF_TEST
    if (args && args[0] == '/' && (args[1] == 't' || args[1] == 'T')) {
        draw_da_window(wx, wy, ww, wh, "hobbyOS GEOS - System Info");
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
        uint32_t now = g_api->get_ticks();

        if (redraw) {
            char line[80], num[16], num2[16], scrap_dir[40];
            uint16_t ram_kb = os_mem_avail() >> 6;
            uint16_t ems_free = os_ems_avail();
            uint16_t ems_tot  = os_ems_total();

            draw_da_window(wx, wy, ww, wh, "hobbyOS GEOS - System Info");

            s_cpy(line, "CPU:   ");
            s_cat(line, os_cpu_name(os_cpu_type()));
            if (os_fpu_present()) s_cat(line, " + 8087 FPU");
            g_api->draw_text_clip(wx + 14, wy + 22, ww - 28, line, 0);

            s_cpy(line, "Video: ");
            if (g_api->video_mode == GEOS_VID_VGA) s_cat(line, "VGA Mode 12h (640x200 2xH)");
            else                                   s_cat(line, "CGA Mode 06h (640x200 1:1)");
            g_api->draw_text_clip(wx + 14, wy + 35, ww - 28, line, 0);

            s_cpy(line, "Conv RAM Free: ");
            u16_str(ram_kb, num); s_cat(line, num); s_cat(line, " KB");
            g_api->draw_text_clip(wx + 14, wy + 48, ww - 28, line, 0);

            if (ems_tot > 0) {
                s_cpy(line, "Lo-tech EMS:   ");
                u16_str((uint16_t)(ems_free << 4), num);
                u16_str((uint16_t)(ems_tot << 4), num2);
                s_cat(line, num); s_cat(line, " / "); s_cat(line, num2); s_cat(line, " KB free");
            } else {
                uint16_t xms_free = os_xms_avail();
                uint16_t xms_tot  = os_xms_total();
                s_cpy(line, "XMS 2.0 Ext:   ");
                u16_str(xms_free, num); u16_str(xms_tot, num2);
                s_cat(line, num); s_cat(line, " / "); s_cat(line, num2); s_cat(line, " KB free");
            }
            g_api->draw_text_clip(wx + 14, wy + 61, ww - 28, line, 0);

            g_api->scrap_get_dir(scrap_dir, sizeof(scrap_dir));
            s_cpy(line, "Scrap Store:   "); s_cat(line, scrap_dir);
            g_api->draw_text_clip(wx + 14, wy + 74, ww - 28, line, 0);

            {
                const geos_session_t __far *sess = g_api->get_session();
                char root[40];
                uint16_t i = 0;
                while (i + 1 < sizeof(root) && sess->geos_root[i]) { root[i] = sess->geos_root[i]; i++; }
                root[i] = '\0';
                s_cpy(line, "GEOS Root:     "); s_cat(line, root);
                g_api->draw_text_clip(wx + 14, wy + 87, ww - 28, line, 0);
            }

            s_cpy(line, "BIOS Ticks:    ");
            u32_str(now, num); s_cat(line, num); s_cat(line, " (18.2 Hz)");
            g_api->draw_text_clip(wx + 14, wy + 100, ww - 28, line, 0);

            g_api->draw_button(wx + (ww - 64) / 2, wy + wh - 22, 64, 15, "OK", 1);
            g_api->flush();
            last_tick = now;
            redraw = 0;
        } else if (now - last_tick >= 18) {
            /* Partial dirty-rect update: only repaint the single BIOS Ticks line */
            char line[48], num[16];
            last_tick = now;
            s_cpy(line, "BIOS Ticks:    ");
            u32_str(now, num); s_cat(line, num); s_cat(line, " (18.2 Hz)");
            g_api->rect_fill(wx + 14, wy + 100, ww - 28, 10, PAT_WHITE);
            g_api->draw_text_clip(wx + 14, wy + 100, ww - 28, line, 0);
            g_api->flush();
        }

        g_api->input_poll(&key, &click, &rclick, &mx, &my, &btns);
        if (key == KEY_ESC || key == KEY_ENTER || key == ' ') break;
        if (click && (pt_in(mx, my, wx + 2, wy + 1, 14, 13) ||
                      pt_in(mx, my, wx + (ww - 64) / 2, wy + wh - 22, 64, 15))) {
            break;
        }
    }

    g_api->app_exit(0);
}
