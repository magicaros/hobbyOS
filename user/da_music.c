/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS GEOS Desk Accessory: Music Player (/GEOS/DA/MUSIC.DA)
 * Background OPL3/OPL2/PC-Speaker .IMF music player over INT 0x60.
 * - Auto-loads the currently selected .IMF file from deskTop (or CLI arg)
 * - Prompts for a filename if no .IMF is selected (and nothing is playing)
 * - Displays a live partial-dirty-rect progress bar with Stop & Background
 */

#include "geos_api.h"

static const geos_api_t __far *g_api = 0;

static void s_cpy(char *d, const char *s) { while ((*d++ = *s++) != 0) {} }
static void s_ncpy(char *d, const char *s, uint16_t m) {
    uint16_t i = 0;
    if (!m) return;
    while (i + 1 < m && s[i]) { d[i] = s[i]; i++; }
    d[i] = '\0';
}
static void s_cat(char *d, const char *s) { while (*d) d++; while ((*d++ = *s++) != 0) {} }
static char s_up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static int  pt_in(int16_t px, int16_t py, int16_t x, int16_t y, int16_t w, int16_t h) {
    return (px >= x && px < x + w && py >= y && py < y + h);
}
static void u16_str(uint16_t v, char *o) {
    char t[8]; uint16_t n = 0;
    if (!v) { o[0] = '0'; o[1] = '\0'; return; }
    while (v) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n) *o++ = t[--n];
    *o = '\0';
}

static int ends_with_imf(const char *s) {
    uint16_t n = 0;
    while (s[n]) n++;
    if (n < 4) return 0;
    return (s[n - 4] == '.' &&
            s_up(s[n - 3]) == 'I' &&
            s_up(s[n - 2]) == 'M' &&
            s_up(s[n - 1]) == 'F');
}

static int contains_ci(const char *hay, const char *ndl) {
    while (*hay) {
        const char *h = hay, *n = ndl;
        while (*h && *n && s_up(*h) == s_up(*n)) { h++; n++; }
        if (*n == '\0') return 1;
        hay++;
    }
    return 0;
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

static int icmp_str(const char *a, const char *b) {
    while (*a && *b && s_up(*a) == s_up(*b)) { a++; b++; }
    return (int)(uint8_t)s_up(*a) - (int)(uint8_t)s_up(*b);
}

static const char *base_name(const char *path) {
    const char *f = path, *p = path;
    while (*p) {
        if (*p == '/' || *p == '\\' || *p == ':') f = p + 1;
        p++;
    }
    return f;
}

static int start_imf_file(const char *path) {
    int32_t fsize = os_file_size(path);
    uint16_t rate, seg;
    void __far *buf;
    int rd;
    const char *fname = path, *p = path;

    if (fsize <= 0 || fsize > 32768L) {
        g_api->dlg_alert("Music Player", "Cannot load IMF (missing or >32 KB):", path);
        return -1;
    }

    if (contains_ci(path, "wonderin") || contains_ci(path, "wolf") ||
        contains_ci(path, "700") || contains_ci(path, ".wlf")) {
        rate = 700;
    } else {
        rate = 560;
    }

    seg = os_mem_alloc((uint16_t)((fsize + 15L) >> 4));
    if (!seg) {
        g_api->dlg_alert("Music Player", "Not enough conventional RAM", "to load IMF track.");
        return -1;
    }
    buf = (void __far *)MK_FP(seg, 0);
    rd = os_file_read_offset(path, buf, (uint16_t)fsize, 0);
    if (rd <= 0) {
        os_mem_free(seg);
        g_api->dlg_alert("Music Player", "Error reading file:", path);
        return -1;
    }

    while (*p) {
        if (*p == '/' || *p == '\\' || *p == ':') fname = p + 1;
        p++;
    }

    if (os_sound_bg_play(rate, 1, (uint16_t)rd, buf, fname) != 0) {
        os_mem_free(seg);
        g_api->dlg_alert("Music Player", "Failed to start background IMF.", 0);
        return -1;
    }
    os_mem_free(seg);
    return 0;
}

static void draw_progress_bar(int16_t bx, int16_t by, int16_t bw, int16_t bh,
                              const os_sound_bg_status_t *st) {
    uint16_t pos16 = (uint16_t)(st->current_pos >> 4);
    uint16_t tot16 = (uint16_t)(st->total_bytes >> 4);
    int16_t fill_w = 0;
    uint16_t pct = 0;
    char plbl[24], n1[8];

    if (st->active && tot16 > 0) {
        if (pos16 > tot16) pos16 = tot16;
        while (tot16 > 200) { pos16 >>= 1; tot16 >>= 1; }
        if (tot16 == 0) tot16 = 1;
        fill_w = (int16_t)((pos16 * (uint16_t)(bw - 4)) / tot16);
        pct = (uint16_t)((pos16 * 100U) / tot16);
    }

    g_api->rect_fill(bx, by, bw, bh, PAT_WHITE);
    g_api->rect_frame(bx, by, bw, bh, 0);
    if (fill_w > 0) {
        g_api->rect_fill(bx + 2, by + 2, fill_w, bh - 4, PAT_GRAY50);
        g_api->rect_frame(bx + 2, by + 2, fill_w, bh - 4, 0);
    }

    /* Status percentage right below progress bar */
    g_api->rect_fill(bx, by + bh + 3, bw, 10, PAT_WHITE);
    if (st->active) {
        s_cpy(plbl, "Playing (");
        u16_str(pct, n1); s_cat(plbl, n1);
        s_cat(plbl, "% - ");
        u16_str(st->rate_hz, n1); s_cat(plbl, n1);
        s_cat(plbl, " Hz, looping)");
    } else {
        s_cpy(plbl, "Stopped");
    }
    g_api->draw_text_clip(bx, by + bh + 4, bw, plbl, 0);
}

void app_main(void) {
    const char *args = os_get_args();
    int16_t wx = 150, wy = 42, ww = 340, wh = 108;
    int16_t bx = wx + 14, by = wy + 40, bw = ww - 28, bh = 14;
    os_sound_bg_status_t st;
    char path[96];
    uint32_t last_tick = 0;
    uint8_t redraw = 1;

    g_api = geos_api_connect();
    if (!g_api) {
        os_puts("MUSIC.DA requires hobbyOS GEOS.\n");
        os_exit(1);
    }

#ifdef GEOS_SELF_TEST
    if (args && args[0] == '/' && (args[1] == 't' || args[1] == 'T')) {
        draw_da_window(wx, wy, ww, wh, "Music Player");
        g_api->flush();
        g_api->app_exit(0);
    }
#endif

    path[0] = '\0';
    if (args && args[0] && ends_with_imf(args)) {
        s_ncpy(path, args, sizeof(path));
    } else {
        const geos_session_t __far *sess = g_api->get_session();
        uint16_t i = 0;
        while (i + 1 < sizeof(path) && sess->selected_path[i]) {
            path[i] = sess->selected_path[i];
            i++;
        }
        path[i] = '\0';
        if (!ends_with_imf(path)) path[0] = '\0';
    }

    g_api->cursor_show();

    {
        uint8_t playing = (uint8_t)(os_sound_bg_status((os_sound_bg_status_t __far *)&st) && st.active);
        if (path[0]) {
            /* Only start if nothing is playing or a different .IMF was selected */
            if (!playing || icmp_str(base_name(path), st.name) != 0) {
                if (start_imf_file(path) != 0) {
                    g_api->app_exit(0);
                }
            }
        } else if (!playing) {
            /* Neither selected .IMF nor active background song: prompt user */
            s_cpy(path, "/MUSIC/ODE.IMF");
            if (!g_api->dlg_input("Music Player", "Enter .IMF file path:", path, sizeof(path)) || !path[0]) {
                g_api->app_exit(0);
            }
            if (start_imf_file(path) != 0) {
                g_api->app_exit(0);
            }
        }
    }

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0, rclick = 0, btns = 0;
        int16_t mx = 0, my = 0;
        uint32_t now = g_api->get_ticks();

        if (redraw) {
            char tline[64];
            os_sound_bg_status((os_sound_bg_status_t __far *)&st);
            draw_da_window(wx, wy, ww, wh, "Music Player (IMF)");

            s_cpy(tline, "Track: ");
            s_cat(tline, st.active && st.name[0] ? st.name : "(None)");
            g_api->draw_text_clip(wx + 14, wy + 22, ww - 28, tline, 0);

            draw_progress_bar(bx, by, bw, bh, &st);

            g_api->hline(wx + 1, wy + wh - 24, ww - 2, 0);
            g_api->draw_button(wx + 44,  wy + wh - 20, 108, 15, "Stop", 0);
            g_api->draw_button(wx + 188, wy + wh - 20, 108, 15, "Background", 1);
            g_api->flush();
            last_tick = now;
            redraw = 0;
        } else if (now - last_tick >= 9) {
            /* Partial dirty-rect update: only repaint progress bar & status */
            last_tick = now;
            os_sound_bg_status((os_sound_bg_status_t __far *)&st);
            draw_progress_bar(bx, by, bw, bh, &st);
            g_api->flush();
        }

        g_api->input_poll(&key, &click, &rclick, &mx, &my, &btns);

        if (key == KEY_ESC || key == KEY_ENTER || key == 'b' || key == 'B') {
            /* Keep playing in background and close DA */
            break;
        } else if (key == 's' || key == 'S') {
            os_sound_bg_stop();
            break;
        }

        if (click) {
            /* Close [X] or Background button: keep playing in background */
            if (pt_in(mx, my, wx + 2, wy + 1, 14, 13) ||
                pt_in(mx, my, wx + 188, wy + wh - 20, 108, 15)) {
                break;
            }
            /* Stop button: silence OPL/Speaker and close */
            if (pt_in(mx, my, wx + 44, wy + wh - 20, 108, 15)) {
                os_sound_bg_stop();
                break;
            }
        }
    }

    g_api->app_exit(0);
}
