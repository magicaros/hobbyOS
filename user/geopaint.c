/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS geoPaint (/GEOS/APPS/GEOPAINT.GEO)
 * Native 1-bit GEOS Paint Studio running on the resident INT 0x60 GEOS API.
 * Features:
 * - Tools: Pencil, Eraser, Line, Box, Filled Box, Circle, Flood Fill, Text,
 *   Marquee Select, Paste PHOTO.SCR
 * - 7 GEOS Fill Patterns + 1-level instant Undo
 * - VLIR 4-strip .VLR save/load with auto-generated 24x21 thumbnail icon
 * - Standardized PHOTO.SCR Copy/Cut/Paste exchange
 */

#include "geos_api.h"

static const geos_api_t __far *g_api = 0;

/* Tiny freestanding helpers */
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
static int  pt_in(int16_t px, int16_t py, int16_t x, int16_t y, int16_t w, int16_t h) {
    return (px >= x && px < x + w && py >= y && py < y + h);
}

/* Canvas geometry (byte-aligned x=64..631 -> 568x152 = 71 bytes/row * 152 rows) */
#define CV_X        64
#define CV_Y        18
#define CV_W        568
#define CV_H        152
#define CV_STRIDE   71
#define CV_STRIP_H  38   /* 4 VLIR strips * 38 rows = 152 rows (2,698 B/strip) */
#define CV_STRIP_B  (CV_STRIDE * CV_STRIP_H)
#define CV_TOTAL_B  (CV_STRIDE * CV_H)
#define CV_PARAS    ((CV_TOTAL_B + 15) >> 4)

/* Tool IDs */
#define TOOL_PEN    0
#define TOOL_ERASE  1
#define TOOL_LINE   2
#define TOOL_BOX    3
#define TOOL_FBOX   4
#define TOOL_CIRCLE 5
#define TOOL_FILL   6
#define TOOL_TEXT   7
#define TOOL_SELECT 8
#define TOOL_PASTE  9
#define TOOL_COUNT  10

static const char *s_tool_names[TOOL_COUNT] = {
    "Pen", "Ers", "Lin", "Box", "Fil", "Cir", "Bkt", "Txt", "Sel", "Pst"
};

/* Menu commands */
#define CMD_ABOUT       101
#define CMD_DA_NOTEPAD  102
#define CMD_DA_CALC     103
#define CMD_DA_SYSINFO  104
#define CMD_QUIT        105

#define CMD_FILE_NEW    201
#define CMD_FILE_OPEN   202
#define CMD_FILE_SAVE   203
#define CMD_FILE_SAVEAS 204

#define CMD_EDIT_UNDO   301
#define CMD_EDIT_CUT    302
#define CMD_EDIT_COPY   303
#define CMD_EDIT_PASTE  304
#define CMD_EDIT_CLEAR  305
#define CMD_EDIT_INVERT 306

#define CMD_BRUSH_1     401
#define CMD_BRUSH_3     402

static const geos_fmenu_item_t s_m_app[] = {
    { "About geoPaint", CMD_ABOUT,      1 },
    { 0,                0,              0 },
    { "Note Pad",       CMD_DA_NOTEPAD, 1 },
    { "Calculator",     CMD_DA_CALC,    1 },
    { "System Info",    CMD_DA_SYSINFO, 1 },
    { 0,                0,              0 },
    { "Quit to deskTop",CMD_QUIT,       1 }
};

static const geos_fmenu_item_t s_m_file[] = {
    { "New Canvas",     CMD_FILE_NEW,    1 },
    { "Open .VLR...",   CMD_FILE_OPEN,   1 },
    { "Save",           CMD_FILE_SAVE,   1 },
    { "Save As...",     CMD_FILE_SAVEAS, 1 }
};

static const geos_fmenu_item_t s_m_edit[] = {
    { "Undo",           CMD_EDIT_UNDO,   1 },
    { 0,                0,               0 },
    { "Cut  (PHOTO.SCR)", CMD_EDIT_CUT,  1 },
    { "Copy (PHOTO.SCR)", CMD_EDIT_COPY, 1 },
    { "Paste PHOTO.SCR",  CMD_EDIT_PASTE,1 },
    { 0,                0,               0 },
    { "Clear Canvas",   CMD_EDIT_CLEAR,  1 },
    { "Invert Canvas",  CMD_EDIT_INVERT, 1 }
};

static const geos_fmenu_item_t s_m_opt[] = {
    { "Brush 1px",      CMD_BRUSH_1, 1 },
    { "Brush 3px",      CMD_BRUSH_3, 1 }
};

static geos_fmenu_t s_menus[4] = {
    { "geoPaint", 0, 0, 7, s_m_app  },
    { "File",     0, 0, 4, s_m_file },
    { "Edit",     0, 0, 8, s_m_edit },
    { "Options",  0, 0, 2, s_m_opt  }
};

/* Active paint state */
static uint8_t  s_tool = TOOL_PEN;
static uint8_t  s_pat  = PAT_BLACK;
static uint8_t  s_brush = 1;
static char     s_file_path[80];
static uint16_t s_undo_seg = 0;

/* Marquee selection box (canvas coordinates) */
static uint8_t  s_has_sel = 0;
static int16_t  s_sel_x = 0, s_sel_y = 0, s_sel_w = 0, s_sel_h = 0;

/* Scratch buffer for VLIR strip / PHOTO.SCR I/O (2,800 bytes) */
static uint8_t  s_strip_buf[2800];

/* =========================================================================
 * Canvas Undo, Pattern & Drawing Helpers
 * ========================================================================= */
static void canvas_save_undo(void) {
    uint8_t __far *fb;
    uint8_t __far *ub;
    uint16_t y, x;
    if (!s_undo_seg) return;
    fb = g_api->fb_ptr();
    ub = (uint8_t __far *)MK_FP(s_undo_seg, 0);
    for (y = 0; y < CV_H; y++) {
        uint16_t foff = (uint16_t)(((CV_Y + y) << 6) + ((CV_Y + y) << 4) + (CV_X >> 3));
        uint16_t uoff = (uint16_t)(y * CV_STRIDE);
        for (x = 0; x < CV_STRIDE; x++) ub[uoff + x] = fb[foff + x];
    }
}

static void canvas_restore_undo(void) {
    uint8_t __far *fb;
    uint8_t __far *ub;
    uint16_t y, x;
    if (!s_undo_seg) return;
    fb = g_api->fb_ptr();
    ub = (uint8_t __far *)MK_FP(s_undo_seg, 0);
    for (y = 0; y < CV_H; y++) {
        uint16_t foff = (uint16_t)(((CV_Y + y) << 6) + ((CV_Y + y) << 4) + (CV_X >> 3));
        uint16_t uoff = (uint16_t)(y * CV_STRIDE);
        for (x = 0; x < CV_STRIDE; x++) fb[foff + x] = ub[uoff + x];
    }
    g_api->dirty_add(CV_X, CV_Y, CV_W, CV_H);
    g_api->flush();
}

static uint8_t pat_pixel(uint8_t pat, int16_t x, int16_t y) {
    switch (pat) {
    case PAT_BLACK:   return 0;
    case PAT_WHITE:   return 1;
    case PAT_GRAY50:  return (uint8_t)(((x ^ y) & 1) ? 0 : 1);
    case PAT_GRAY25:  return (uint8_t)(((y & 1) || (x & 1)) ? 1 : 0);
    case PAT_GRAY75:  return (uint8_t)(((y & 1) && (x & 1)) ? 1 : 0);
    case PAT_HSTRIPE: return (uint8_t)((y & 1) ? 1 : 0);
    case PAT_DIAG:    return (uint8_t)((((x + y) & 3) == 0) ? 0 : 1);
    default:          return 0;
    }
}

static void cv_putpixel(int16_t x, int16_t y, uint8_t val) {
    if (x < CV_X || x >= CV_X + CV_W || y < CV_Y || y >= CV_Y + CV_H) return;
    g_api->putpixel(x, y, val);
}

static void cv_brush_dab(int16_t x, int16_t y, uint8_t erase) {
    if (erase) {
        int16_t dx, dy;
        for (dy = -2; dy <= 2; dy++)
            for (dx = -2; dx <= 2; dx++)
                cv_putpixel(x + dx, y + dy, 1);
    } else if (s_brush <= 1) {
        cv_putpixel(x, y, pat_pixel(s_pat, x, y));
    } else {
        int16_t dx, dy;
        for (dy = -1; dy <= 1; dy++)
            for (dx = -1; dx <= 1; dx++)
                cv_putpixel(x + dx, y + dy, pat_pixel(s_pat, x + dx, y + dy));
    }
}

static void cv_draw_line_brush(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t erase) {
    int16_t dx = x1 - x0, dy = y1 - y0;
    int16_t sx = (dx >= 0) ? 1 : -1, sy = (dy >= 0) ? 1 : -1, err;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    err = dx - dy;
    while (1) {
        cv_brush_dab(x0, y0, erase);
        if (x0 == x1 && y0 == y1) break;
        {
            int16_t e2 = err << 1;
            if (e2 > -dy) { err -= dy; x0 += sx; }
            if (e2 < dx)  { err += dx; y0 += sy; }
        }
    }
}

static void cv_draw_circle(int16_t cx, int16_t cy, int16_t r) {
    int16_t x = r, y = 0, err = 1 - r;
    if (r <= 0) { cv_putpixel(cx, cy, 0); return; }
    while (x >= y) {
        cv_putpixel(cx + x, cy + y, 0); cv_putpixel(cx + y, cy + x, 0);
        cv_putpixel(cx - y, cy + x, 0); cv_putpixel(cx - x, cy + y, 0);
        cv_putpixel(cx - x, cy - y, 0); cv_putpixel(cx - y, cy - x, 0);
        cv_putpixel(cx + y, cy - x, 0); cv_putpixel(cx + x, cy - y, 0);
        y++;
        if (err < 0) err += (y << 1) + 1;
        else { x--; err += ((y - x) << 1) + 1; }
    }
}

/* Bounded non-recursive scanline flood fill (safe on 8088 stack) */
#define FILL_STACK_MAX 256
static int16_t s_fs_x[FILL_STACK_MAX];
static int16_t s_fs_y[FILL_STACK_MAX];

static void cv_flood_fill(int16_t sx, int16_t sy) {
    uint8_t target;
    uint8_t mark_v;
    uint16_t sp = 0;
    int16_t min_x = sx, max_x = sx, min_y = sy, max_y = sy;

    if (!pt_in(sx, sy, CV_X, CV_Y, CV_W, CV_H)) return;
    target = g_api->getpixel(sx, sy);
    if (s_pat == PAT_BLACK && target == 0) return;
    if (s_pat == PAT_WHITE && target == 1) return;

    /* Pass 1: mark the entire connected region with solid (target ^ 1) */
    mark_v = (uint8_t)(target ^ 1);
    s_fs_x[sp] = sx; s_fs_y[sp] = sy; sp++;

    while (sp > 0) {
        int16_t x, y, lx, rx;
        uint8_t above_pushed = 0, below_pushed = 0;
        sp--;
        x = s_fs_x[sp]; y = s_fs_y[sp];
        if (g_api->getpixel(x, y) != target) continue;

        lx = x;
        while (lx > CV_X && g_api->getpixel(lx - 1, y) == target) lx--;
        rx = x;
        while (rx + 1 < CV_X + CV_W && g_api->getpixel(rx + 1, y) == target) rx++;

        if (lx < min_x) min_x = lx;
        if (rx > max_x) max_x = rx;
        if (y  < min_y) min_y = y;
        if (y  > max_y) max_y = y;

        for (x = lx; x <= rx; x++) {
            g_api->putpixel(x, y, mark_v);

            if (y > CV_Y) {
                if (g_api->getpixel(x, y - 1) == target) {
                    if (!above_pushed && sp < FILL_STACK_MAX) {
                        s_fs_x[sp] = x; s_fs_y[sp] = y - 1; sp++;
                        above_pushed = 1;
                    }
                } else above_pushed = 0;
            }
            if (y + 1 < CV_Y + CV_H) {
                if (g_api->getpixel(x, y + 1) == target) {
                    if (!below_pushed && sp < FILL_STACK_MAX) {
                        s_fs_x[sp] = x; s_fs_y[sp] = y + 1; sp++;
                        below_pushed = 1;
                    }
                } else below_pushed = 0;
            }
        }
    }

    /* Pass 2: apply dither/hatch pattern to every pixel flipped vs undo snapshot */
    if (s_pat != PAT_BLACK && s_pat != PAT_WHITE && s_undo_seg) {
        const uint8_t __far *ub = (const uint8_t __far *)MK_FP(s_undo_seg, 0);
        int16_t x, y;
        for (y = min_y; y <= max_y; y++) {
            uint16_t urow = (uint16_t)((uint16_t)(y - CV_Y) * CV_STRIDE);
            for (x = min_x; x <= max_x; x++) {
                uint16_t cx = (uint16_t)(x - CV_X);
                uint8_t old_v = (ub[urow + (cx >> 3)] & (0x80 >> (cx & 7))) ? 1 : 0;
                if (g_api->getpixel(x, y) != old_v) {
                    g_api->putpixel(x, y, pat_pixel(s_pat, x, y));
                }
            }
        }
    }
    g_api->flush();
}

/* =========================================================================
 * VLIR 4-Strip Save/Load + Auto-Generated 24x21 Thumbnail Icon!
 * ========================================================================= */
static void build_thumbnail_icon(uint8_t *out_icon) {
    uint16_t r, c;
    s_zero(out_icon, GEOS_ICON_BYTES);
    /* Border frame on 24x21 icon */
    out_icon[0] = 0xFF; out_icon[1] = 0xFF; out_icon[2] = 0xFF;
    out_icon[20 * 3] = 0xFF; out_icon[20 * 3 + 1] = 0xFF; out_icon[20 * 3 + 2] = 0xFF;
    for (r = 1; r < 20; r++) {
        out_icon[r * 3] |= 0x80;
        out_icon[r * 3 + 2] |= 0x01;
        for (c = 1; c < 23; c++) {
            int16_t sx = CV_X + (int16_t)(c * 24);
            int16_t sy = CV_Y + (int16_t)(r * 7);
            if (g_api->getpixel(sx, sy) == 0) {
                out_icon[r * 3 + (c >> 3)] |= (uint8_t)(0x80 >> (c & 7));
            }
        }
    }
}

static int save_vlir_painting(const char *path) {
    uint8_t icon[GEOS_ICON_BYTES];
    uint8_t __far *fb = g_api->fb_ptr();
    uint8_t strip;

    build_thumbnail_icon(icon);
    if (g_api->vlir_create(path, VLIR_TYPE_PAINT, "geoPaint", "geoPaint 568x152 4-Strip", icon) != 0) {
        return -1;
    }

    for (strip = 0; strip < 4; strip++) {
        uint16_t y, x, dst = 0;
        for (y = 0; y < CV_STRIP_H; y++) {
            uint16_t py = CV_Y + (uint16_t)strip * CV_STRIP_H + y;
            uint16_t foff = (uint16_t)((py << 6) + (py << 4) + (CV_X >> 3));
            for (x = 0; x < CV_STRIDE; x++) {
                s_strip_buf[dst++] = fb[foff + x];
            }
        }
        if (g_api->vlir_write_record(path, strip, (const void __far *)s_strip_buf, CV_STRIP_B) != 0) {
            return -1;
        }
    }
    return 0;
}

static int load_vlir_painting(const char *path) {
    uint8_t __far *fb = g_api->fb_ptr();
    uint8_t strip;

    canvas_save_undo();
    for (strip = 0; strip < 4; strip++) {
        int rd = g_api->vlir_read_record(path, strip, (void __far *)s_strip_buf, CV_STRIP_B);
        if (rd == CV_STRIP_B) {
            uint16_t y, x, src = 0;
            for (y = 0; y < CV_STRIP_H; y++) {
                uint16_t py = CV_Y + (uint16_t)strip * CV_STRIP_H + y;
                uint16_t foff = (uint16_t)((py << 6) + (py << 4) + (CV_X >> 3));
                for (x = 0; x < CV_STRIDE; x++) {
                    fb[foff + x] = s_strip_buf[src++];
                }
            }
        }
    }
    g_api->dirty_add(CV_X, CV_Y, CV_W, CV_H);
    g_api->flush();
    return 0;
}

/* =========================================================================
 * PHOTO.SCR Copy / Cut / Paste
 * ========================================================================= */
static void copy_sel_to_photo_scrap(uint8_t cut) {
    int16_t sx, sy, sw, sh, r, c;
    uint16_t stride, bytes;

    if (s_has_sel && s_sel_w > 0 && s_sel_h > 0) {
        sx = s_sel_x; sy = s_sel_y; sw = s_sel_w; sh = s_sel_h;
    } else {
        sx = CV_X; sy = CV_Y; sw = 128; sh = 64;
    }
    stride = (uint16_t)((sw + 7) >> 3);
    bytes = stride * (uint16_t)sh;
    if (bytes > sizeof(s_strip_buf)) {
        sh = (int16_t)(sizeof(s_strip_buf) / stride);
        bytes = stride * (uint16_t)sh;
    }
    s_zero(s_strip_buf, bytes);
    for (r = 0; r < sh; r++) {
        for (c = 0; c < sw; c++) {
            /* PHOTO.SCR convention: 1 = black ink, 0 = white paper */
            if (g_api->getpixel(sx + c, sy + r) == 0) {
                s_strip_buf[(uint16_t)r * stride + (c >> 3)] |= (uint8_t)(0x80 >> (c & 7));
            }
        }
    }
    g_api->scrap_write_photo((uint16_t)sw, (uint16_t)sh, (const uint8_t __far *)s_strip_buf, bytes);
    if (cut) {
        canvas_save_undo();
        g_api->rect_fill(sx, sy, sw, sh, PAT_WHITE);
        g_api->flush();
    }
}

static void paste_photo_scrap_at(int16_t px, int16_t py) {
    uint16_t pw = 0, ph = 0;
    int rd = g_api->scrap_read_photo(&pw, &ph, (uint8_t __far *)s_strip_buf, sizeof(s_strip_buf));
    if (rd > 0 && pw > 0 && ph > 0) {
        canvas_save_undo();
        if (px + (int16_t)pw > CV_X + CV_W) pw = (uint16_t)(CV_X + CV_W - px);
        if (py + (int16_t)ph > CV_Y + CV_H) ph = (uint16_t)(CV_Y + CV_H - py);
        g_api->blit_bitmap(px, py, (int16_t)pw, (int16_t)ph, (const uint8_t __far *)s_strip_buf, BLIT_COPY);
        g_api->flush();
    } else {
        g_api->dlg_alert("PHOTO.SCR", "PHOTO.SCR is empty.", "Use Select + Ctrl+C first.");
    }
}

/* =========================================================================
 * UI Chrome Drawing (Toolbox + Pattern Palette + Canvas Border)
 * ========================================================================= */
static void draw_chrome(uint8_t clear_canvas) {
    int i;
    g_api->menu_draw_bar(s_menus, 4, -1);

    /* Left Toolbox */
    g_api->rect_fill(0, GEOS_MENU_BAR_H, 62, 162, PAT_GRAY50);
    for (i = 0; i < TOOL_COUNT; i++) {
        int16_t tx = 3 + (i & 1) * 29;
        int16_t ty = 18 + (i >> 1) * 30;
        g_api->draw_button(tx, ty, 27, 26, s_tool_names[i], (uint8_t)(i == s_tool));
    }

    /* Canvas Frame */
    g_api->rect_fill(62, GEOS_MENU_BAR_H, GEOS_W - 62, 4, PAT_GRAY50);
    g_api->rect_fill(62, CV_Y, 2, CV_H, PAT_GRAY50);
    g_api->rect_fill(CV_X + CV_W, CV_Y, 8, CV_H, PAT_GRAY50);
    g_api->rect_fill(62, CV_Y + CV_H, GEOS_W - 62, 6, PAT_GRAY50);
    g_api->rect_frame(CV_X - 1, CV_Y - 1, CV_W + 2, CV_H + 2, 0);
    if (clear_canvas) {
        g_api->rect_fill(CV_X, CV_Y, CV_W, CV_H, PAT_WHITE);
    }

    /* Bottom Pattern Bar */
    g_api->rect_fill(0, 176, GEOS_W, 24, PAT_WHITE);
    g_api->hline(0, 176, GEOS_W, 0);
    for (i = 0; i < 7; i++) {
        int16_t px = 6 + i * 28;
        g_api->rect_fill(px, 180, 24, 16, (uint8_t)i);
        g_api->rect_frame(px, 180, 24, 16, 0);
        if ((uint8_t)i == s_pat) {
            g_api->rect_frame(px - 2, 178, 28, 20, 0);
        }
    }
    {
        char st[80];
        s_cpy(st, "Tool: "); s_cat(st, s_tool_names[s_tool]);
        s_cat(st, "  |  File: ");
        s_cat(st, s_file_path[0] ? s_file_path : "(Untitled.VLR)");
        g_api->draw_text_clip(212, 184, 420, st, 0);
    }
    g_api->flush();
}

static int dispatch_cmd(uint16_t cmd) {
    switch (cmd) {
    case CMD_ABOUT:
        g_api->dlg_alert("About geoPaint",
                         "Native .GEO 1-Bit Paint Studio (INT 0x60)",
                         "568x152 | 4-Strip VLIR | PHOTO.SCR");
        break;
    case CMD_DA_NOTEPAD: g_api->da_notepad(0); break;
    case CMD_DA_CALC:    g_api->da_calculator(); break;
    case CMD_DA_SYSINFO: g_api->da_sysinfo(); break;
    case CMD_QUIT:       return 1;
    case CMD_FILE_NEW:
        canvas_save_undo();
        s_file_path[0] = '\0';
        s_has_sel = 0;
        draw_chrome(1);
        break;
    case CMD_FILE_OPEN:
        {
            char p[80];
            s_ncpy(p, s_file_path[0] ? s_file_path : "SYS:/GEOS/ART.VLR", sizeof(p));
            if (g_api->dlg_input("Open Painting", "VLIR (.VLR) path:", p, sizeof(p)) && p[0]) {
                s_ncpy(s_file_path, p, sizeof(s_file_path));
                load_vlir_painting(s_file_path);
                draw_chrome(0);
            }
        }
        break;
    case CMD_FILE_SAVE:
        if (!s_file_path[0]) {
            s_cpy(s_file_path, "SYS:/GEOS/ART.VLR");
            if (!g_api->dlg_input("Save Painting", "Save as (.VLR):", s_file_path, sizeof(s_file_path))) {
                s_file_path[0] = '\0';
                break;
            }
        }
        if (save_vlir_painting(s_file_path) == 0) {
            draw_chrome(0);
            g_api->dlg_alert("Saved", "Saved 4-strip VLIR with thumbnail icon:", s_file_path);
        } else {
            g_api->dlg_alert("Save Failed", "Could not write file:", s_file_path);
        }
        break;
    case CMD_FILE_SAVEAS:
        {
            char p[80];
            s_ncpy(p, s_file_path[0] ? s_file_path : "SYS:/GEOS/ART.VLR", sizeof(p));
            if (g_api->dlg_input("Save As", "VLIR (.VLR) path:", p, sizeof(p)) && p[0]) {
                s_ncpy(s_file_path, p, sizeof(s_file_path));
                if (save_vlir_painting(s_file_path) == 0) {
                    draw_chrome(0);
                    g_api->dlg_alert("Saved", "Saved 4-strip VLIR with thumbnail icon:", s_file_path);
                } else g_api->dlg_alert("Save Failed", "Could not write file:", s_file_path);
            }
        }
        break;
    case CMD_EDIT_UNDO:   canvas_restore_undo(); break;
    case CMD_EDIT_CUT:    copy_sel_to_photo_scrap(1); break;
    case CMD_EDIT_COPY:   copy_sel_to_photo_scrap(0); break;
    case CMD_EDIT_PASTE:  paste_photo_scrap_at(CV_X + 16, CV_Y + 16); break;
    case CMD_EDIT_CLEAR:  canvas_save_undo(); g_api->rect_fill(CV_X, CV_Y, CV_W, CV_H, PAT_WHITE); g_api->flush(); break;
    case CMD_EDIT_INVERT: canvas_save_undo(); g_api->rect_invert(CV_X, CV_Y, CV_W, CV_H); g_api->flush(); break;
    case CMD_BRUSH_1:     s_brush = 1; break;
    case CMD_BRUSH_3:     s_brush = 3; break;
    }
    return 0;
}

void app_main(void) {
    const char *args = os_get_args();
    uint8_t self_test = 0;

    g_api = geos_api_connect();
    if (!g_api) {
        os_puts("GEOPAINT.GEO requires hobbyOS GEOS (run 'geos').\n");
        os_exit(1);
    }

    s_undo_seg = os_mem_alloc(CV_PARAS);
    s_file_path[0] = '\0';

    if (args && args[0] == '/' && (args[1] == 't' || args[1] == 'T')) {
        self_test = 1;
    } else if (args && args[0]) {
        s_ncpy(s_file_path, args, sizeof(s_file_path));
    }

    g_api->menu_layout(s_menus, 4);
    draw_chrome(1);
    if (s_file_path[0]) load_vlir_painting(s_file_path);
    canvas_save_undo();
    g_api->cursor_show();

    if (self_test) {
        static const char *tp = "SYS:/GEOS/PTEST.VLR";
        uint16_t pw = 0, ph = 0;
        os_mkdir("SYS:/GEOS");
        g_api->rect_fill(CV_X + 20, CV_Y + 20, 40, 20, PAT_GRAY50);
        cv_draw_circle(CV_X + 120, CV_Y + 60, 24);
        g_api->flush();
        if (save_vlir_painting(tp) != 0) { os_exit(1); }
        g_api->rect_fill(CV_X, CV_Y, CV_W, CV_H, PAT_WHITE);
        load_vlir_painting(tp);
        os_file_delete(tp);
        s_has_sel = 1; s_sel_x = CV_X + 20; s_sel_y = CV_Y + 20; s_sel_w = 32; s_sel_h = 16;
        copy_sel_to_photo_scrap(0);
        if (g_api->scrap_read_photo(&pw, &ph, (uint8_t __far *)s_strip_buf, sizeof(s_strip_buf)) <= 0 ||
            pw != 32 || ph != 16) {
            os_exit(1);
        }
        g_api->cursor_hide();
        if (s_undo_seg) os_mem_free(s_undo_seg);
        os_exit(0);
    }

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0, rclick = 0, btns = 0;
        int16_t mx = 0, my = 0;

        g_api->input_poll(&key, &click, &rclick, &mx, &my, &btns);

        if (key == KEY_ESC) break;
        if (key == KEY_F10) {
            uint16_t cmd = g_api->menu_track(s_menus, 4, 0);
            if (cmd && dispatch_cmd(cmd)) break;
        } else if (key == KEY_CTRL_C) { copy_sel_to_photo_scrap(0); }
        else if (key == KEY_CTRL_X)   { copy_sel_to_photo_scrap(1); }
        else if (key == KEY_CTRL_V)   { paste_photo_scrap_at(CV_X + 16, CV_Y + 16); }
        else if (key == 'u' || key == 'U') { canvas_restore_undo(); }

        if (click) {
            /* Top Menu Bar */
            if (my < GEOS_MENU_BAR_H) {
                uint8_t i;
                for (i = 0; i < 4; i++) {
                    if (mx >= s_menus[i].x && mx < s_menus[i].x + s_menus[i].w) {
                        uint16_t cmd = g_api->menu_track(s_menus, 4, (int8_t)i);
                        if (cmd && dispatch_cmd(cmd)) goto quit_paint;
                        break;
                    }
                }
                continue;
            }
            /* Toolbox */
            if (mx < 62 && my >= 18 && my < 176) {
                int i;
                for (i = 0; i < TOOL_COUNT; i++) {
                    int16_t tx = 3 + (i & 1) * 29;
                    int16_t ty = 18 + (i >> 1) * 30;
                    if (pt_in(mx, my, tx, ty, 27, 26)) {
                        s_tool = (uint8_t)i;
                        draw_chrome(0);
                        break;
                    }
                }
                continue;
            }
            /* Pattern Bar */
            if (my >= 176) {
                int i;
                for (i = 0; i < 7; i++) {
                    if (pt_in(mx, my, 6 + i * 28, 178, 26, 20)) {
                        s_pat = (uint8_t)i;
                        draw_chrome(0);
                        break;
                    }
                }
                continue;
            }
            /* Canvas Drawing */
            if (pt_in(mx, my, CV_X, CV_Y, CV_W, CV_H)) {
                if (s_tool == TOOL_PEN || s_tool == TOOL_ERASE) {
                    int16_t lx = mx, ly = my;
                    canvas_save_undo();
                    cv_brush_dab(mx, my, s_tool == TOOL_ERASE);
                    g_api->flush();
                    while (btns & 1) {
                        g_api->input_poll(0, 0, 0, &mx, &my, &btns);
                        if (mx != lx || my != ly) {
                            cv_draw_line_brush(lx, ly, mx, my, s_tool == TOOL_ERASE);
                            g_api->flush();
                            lx = mx; ly = my;
                        }
                    }
                } else if (s_tool == TOOL_FILL) {
                    canvas_save_undo();
                    cv_flood_fill(mx, my);
                } else if (s_tool == TOOL_TEXT) {
                    char tbuf[64];
                    tbuf[0] = '\0';
                    if (g_api->dlg_input("Paint Text", "Enter text to stamp:", tbuf, sizeof(tbuf)) && tbuf[0]) {
                        canvas_save_undo();
                        g_api->draw_text_clip(mx, my, CV_X + CV_W - mx, tbuf, 0);
                        g_api->flush();
                    }
                } else if (s_tool == TOOL_PASTE) {
                    paste_photo_scrap_at(mx, my);
                } else if (s_tool == TOOL_LINE || s_tool == TOOL_BOX ||
                           s_tool == TOOL_FBOX || s_tool == TOOL_CIRCLE ||
                           s_tool == TOOL_SELECT) {
                    int16_t x0 = mx, y0 = my, ex = mx, ey = my;
                    int16_t old_x = x0, old_y = y0, old_w = 1, old_h = 1;
                    canvas_save_undo();
                    g_api->bg_capture_all();

                    while (btns & 1) {
                        g_api->input_poll(0, 0, 0, &mx, &my, &btns);
                        if (mx < CV_X) mx = CV_X;
                        if (mx >= CV_X + CV_W) mx = CV_X + CV_W - 1;
                        if (my < CV_Y) my = CV_Y;
                        if (my >= CV_Y + CV_H) my = CV_Y + CV_H - 1;

                        if (mx != ex || my != ey) {
                            int16_t rx, ry, rw, rh;
                            /* Erase previous rubber-band preview via RecoverRectangle */
                            g_api->recover_rect(old_x, old_y, old_w, old_h);
                            ex = mx; ey = my;

                            if (s_tool == TOOL_CIRCLE) {
                                int16_t dx = ex - x0, dy = ey - y0, r;
                                if (dx < 0) dx = -dx;
                                if (dy < 0) dy = -dy;
                                r = (dx > dy) ? dx : dy;
                                cv_draw_circle(x0, y0, r);
                                old_x = x0 - r - 1; old_y = y0 - r - 1;
                                old_w = (r << 1) + 3; old_h = (r << 1) + 3;
                            } else {
                                rx = (x0 < ex) ? x0 : ex;
                                ry = (y0 < ey) ? y0 : ey;
                                rw = ((x0 < ex) ? (ex - x0) : (x0 - ex)) + 1;
                                rh = ((y0 < ey) ? (ey - y0) : (y0 - ey)) + 1;
                                if (s_tool == TOOL_LINE) {
                                    g_api->line(x0, y0, ex, ey, 0);
                                } else if (s_tool == TOOL_BOX || s_tool == TOOL_SELECT) {
                                    g_api->rect_frame(rx, ry, rw, rh, 0);
                                } else if (s_tool == TOOL_FBOX) {
                                    g_api->rect_fill(rx, ry, rw, rh, s_pat);
                                    g_api->rect_frame(rx, ry, rw, rh, 0);
                                }
                                old_x = rx; old_y = ry; old_w = rw; old_h = rh;
                            }
                            g_api->flush();
                        }
                    }

                    /* For Marquee Select, remove temporary outline and record selection box */
                    if (s_tool == TOOL_SELECT) {
                        int16_t rx = (x0 < ex) ? x0 : ex;
                        int16_t ry = (y0 < ey) ? y0 : ey;
                        int16_t rw = ((x0 < ex) ? (ex - x0) : (x0 - ex)) + 1;
                        int16_t rh = ((y0 < ey) ? (ey - y0) : (y0 - ey)) + 1;
                        g_api->recover_rect(old_x, old_y, old_w, old_h);
                        s_has_sel = 1;
                        s_sel_x = rx; s_sel_y = ry; s_sel_w = rw; s_sel_h = rh;
                        g_api->flush();
                    }
                }
            }
        }
    }

quit_paint:
    g_api->cursor_hide();
    if (s_undo_seg) os_mem_free(s_undo_seg);
    os_exit(0);
}
