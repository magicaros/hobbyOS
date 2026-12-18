/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS geoIcon (/GEOS/APPS/GEOICON.GEO)
 * Native 24x21 1-bit GEOS Icon Editor running on the resident INT 0x60 API.
 * Features:
 * - Magnified 24x21 pixel grid (14x7 px cells = square aspect on 640x200 CGA)
 * - Left-click/drag draw/toggle, Right-click/drag erase
 * - Live 1:1 Normal & Selected (inverted) deskTop previews
 * - Undo, Clear, Invert, Border, Flip H/V, Shift Up/Down/Left/Right
 * - Load & Stamp 24x21 icon directly into any .VLR file header (offset 56)
 * - Load any built-in GEOS icon as a starting template
 * - Copy/Paste 24x21 icon via PHOTO.SCR (interop with geoPaint/geoWrite)
 * - Export C Hex Array (0x7F,0xFF,0xFE,...) directly to TEXT.SCR
 */

#include "geos_api.h"

static const geos_api_t __far *g_api = 0;
static uint8_t __far *s_fb = 0;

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
static void u16_str(uint16_t v, char *o) {
    char t[8]; uint16_t n = 0;
    if (!v) { o[0] = '0'; o[1] = '\0'; return; }
    while (v) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n) *o++ = t[--n];
    *o = '\0';
}

static void geos_path(const char *sub, char *out, uint16_t cap) {
    const geos_session_t __far *sess = g_api->get_session();
    uint16_t i = 0;
    while (i + 1 < cap && sess->geos_root[i]) { out[i] = sess->geos_root[i]; i++; }
    out[i] = '\0';
    if (sub && sub[0]) {
        if (sub[0] != '/') s_cat(out, "/");
        s_cat(out, sub);
    }
}

/* =========================================================================
 * Icon Buffer & Pixel Manipulation (24x21 = 63 bytes, 1 = black ink)
 * ========================================================================= */
#define ICON_W  24
#define ICON_H  21

static uint8_t  s_icon[GEOS_ICON_BYTES];
static uint8_t  s_undo[GEOS_ICON_BYTES];
static uint8_t  s_has_undo = 0;
static uint8_t  s_dirty = 0;
static char     s_doc_path[80];
static char     s_status[64];
static uint8_t  s_hover_x = 0, s_hover_y = 0;

/* Scratch buffer for PHOTO.SCR / TEXT.SCR C Hex export */
static uint8_t  s_io_buf[1024];

/* Layout constants (640x200) */
#define GRID_X  16
#define GRID_Y  22
#define CELL_W  14   /* 24 * 14 = 336 px */
#define CELL_H  7    /* 21 * 7  = 147 px (2:1 CGA aspect = square cells!) */
#define GRID_W  (ICON_W * CELL_W)
#define GRID_H  (ICON_H * CELL_H)
#define BOT_Y   187
#define BOT_H   13

static uint8_t icon_get(uint8_t x, uint8_t y) {
    if (x >= ICON_W || y >= ICON_H) return 0;
    return (uint8_t)((s_icon[(uint16_t)y * 3 + (x >> 3)] & (0x80 >> (x & 7))) ? 1 : 0);
}

static void icon_set(uint8_t x, uint8_t y, uint8_t v) {
    uint16_t idx;
    uint8_t m;
    if (x >= ICON_W || y >= ICON_H) return;
    idx = (uint16_t)y * 3 + (x >> 3);
    m = (uint8_t)(0x80 >> (x & 7));
    if (v) s_icon[idx] |= m;
    else   s_icon[idx] &= (uint8_t)~m;
}

static void save_undo(void) {
    uint8_t i;
    for (i = 0; i < GEOS_ICON_BYTES; i++) s_undo[i] = s_icon[i];
    s_has_undo = 1;
}

static void do_undo(void) {
    uint8_t i;
    if (!s_has_undo) return;
    for (i = 0; i < GEOS_ICON_BYTES; i++) {
        uint8_t t = s_icon[i];
        s_icon[i] = s_undo[i];
        s_undo[i] = t;
    }
    s_dirty = 1;
}

static void load_preset(uint8_t icon_id, const char *label) {
    const uint8_t __far *src = g_api->get_icon(icon_id);
    uint8_t i;
    save_undo();
    for (i = 0; i < GEOS_ICON_BYTES; i++) s_icon[i] = src[i];
    s_dirty = 1;
    s_cpy(s_status, "Loaded preset: ");
    s_cat(s_status, label);
}

static void op_clear(void) {
    save_undo();
    s_zero(s_icon, GEOS_ICON_BYTES);
    s_dirty = 1;
    s_cpy(s_status, "Cleared 24x21 icon.");
}

static void op_invert(void) {
    uint8_t i;
    save_undo();
    for (i = 0; i < GEOS_ICON_BYTES; i++) s_icon[i] = (uint8_t)~s_icon[i];
    s_dirty = 1;
    s_cpy(s_status, "Inverted icon.");
}

static void op_border(void) {
    uint8_t x, y;
    save_undo();
    for (x = 0; x < ICON_W; x++) { icon_set(x, 0, 1); icon_set(x, ICON_H - 1, 1); }
    for (y = 0; y < ICON_H; y++) { icon_set(0, y, 1); icon_set(ICON_W - 1, y, 1); }
    s_dirty = 1;
    s_cpy(s_status, "Added 1px border.");
}

static void op_flip_h(void) {
    uint8_t x, y;
    save_undo();
    for (y = 0; y < ICON_H; y++) {
        for (x = 0; x < (ICON_W >> 1); x++) {
            uint8_t a = icon_get(x, y);
            uint8_t b = icon_get((uint8_t)(ICON_W - 1 - x), y);
            icon_set(x, y, b);
            icon_set((uint8_t)(ICON_W - 1 - x), y, a);
        }
    }
    s_dirty = 1;
    s_cpy(s_status, "Flipped horizontally.");
}

static void op_flip_v(void) {
    uint8_t y, b;
    save_undo();
    for (y = 0; y < (ICON_H >> 1); y++) {
        uint8_t ry = (uint8_t)(ICON_H - 1 - y);
        for (b = 0; b < 3; b++) {
            uint8_t t = s_icon[(uint16_t)y * 3 + b];
            s_icon[(uint16_t)y * 3 + b] = s_icon[(uint16_t)ry * 3 + b];
            s_icon[(uint16_t)ry * 3 + b] = t;
        }
    }
    s_dirty = 1;
    s_cpy(s_status, "Flipped vertically.");
}

static void op_shift(int8_t dx, int8_t dy) {
    uint8_t tmp[GEOS_ICON_BYTES];
    uint8_t x, y;
    save_undo();
    s_zero(tmp, GEOS_ICON_BYTES);
    for (y = 0; y < ICON_H; y++) {
        int16_t ny = (int16_t)y + dy;
        if (ny < 0 || ny >= ICON_H) continue;
        for (x = 0; x < ICON_W; x++) {
            int16_t nx = (int16_t)x + dx;
            if (nx < 0 || nx >= ICON_W) continue;
            if (icon_get(x, y)) {
                tmp[(uint16_t)ny * 3 + ((uint8_t)nx >> 3)] |= (uint8_t)(0x80 >> (nx & 7));
            }
        }
    }
    for (x = 0; x < GEOS_ICON_BYTES; x++) s_icon[x] = tmp[x];
    s_dirty = 1;
    s_cpy(s_status, "Shifted icon.");
}

/* =========================================================================
 * File & Scrap Operations (.VLR Load/Stamp, PHOTO.SCR, C Hex -> TEXT.SCR)
 * ========================================================================= */
#define VLIR_ICON_OFFSET 56UL

static int load_vlir_icon(const char *path) {
    vlir_header_t hdr;
    uint8_t i;
    if (g_api->vlir_read_header(path, (vlir_header_t __far *)&hdr) != 0) return -1;
    save_undo();
    for (i = 0; i < GEOS_ICON_BYTES; i++) s_icon[i] = hdr.icon[i];
    s_ncpy(s_doc_path, path, sizeof(s_doc_path));
    s_dirty = 0;
    s_cpy(s_status, "Loaded .VLR icon.");
    return 0;
}

static int stamp_vlir_icon(const char *path) {
    vlir_header_t hdr;
    if (g_api->vlir_read_header(path, (vlir_header_t __far *)&hdr) == 0) {
        /* Existing VLIR file: patch ONLY the 63-byte icon at offset 56 */
        if (os_file_write_offset(path, (const void __far *)s_icon,
                                 GEOS_ICON_BYTES, VLIR_ICON_OFFSET) != GEOS_ICON_BYTES) {
            return -1;
        }
    } else {
        /* New standalone .VLR icon document */
        if (g_api->vlir_create(path, VLIR_TYPE_DOC, "geoIcon", "24x21 GEOS Icon",
                               (const uint8_t __far *)s_icon) != 0) {
            return -1;
        }
    }
    s_ncpy(s_doc_path, path, sizeof(s_doc_path));
    s_dirty = 0;
    s_cpy(s_status, "Stamped icon into .VLR!");
    return 0;
}

static int copy_to_photo_scrap(void) {
    if (g_api->scrap_write_photo(ICON_W, ICON_H, (const uint8_t __far *)s_icon,
                                 GEOS_ICON_BYTES) != 0) return -1;
    s_cpy(s_status, "Copied 24x21 icon to PHOTO.SCR.");
    return 0;
}

static int paste_from_photo_scrap(void) {
    uint16_t pw = 0, ph = 0, stride, y, x;
    int rd = g_api->scrap_read_photo(&pw, &ph, (uint8_t __far *)s_io_buf, sizeof(s_io_buf));
    if (rd <= 0 || pw == 0 || ph == 0) return -1;
    stride = (uint16_t)((pw + 7) >> 3);
    save_undo();
    s_zero(s_icon, GEOS_ICON_BYTES);
    for (y = 0; y < ICON_H && y < ph; y++) {
        for (x = 0; x < ICON_W && x < pw; x++) {
            uint16_t off = y * stride + (x >> 3);
            if (off < (uint16_t)rd && (s_io_buf[off] & (0x80 >> (x & 7)))) {
                icon_set((uint8_t)x, (uint8_t)y, 1);
            }
        }
    }
    s_dirty = 1;
    s_cpy(s_status, "Pasted PHOTO.SCR into icon.");
    return 0;
}

/* Format 63-byte C hex array ("0x7F,0xFF,0xFE, ...") into TEXT.SCR */
static int export_c_hex_to_text_scrap(void) {
    static const char hex[] = "0123456789ABCDEF";
    char *out = (char *)s_io_buf;
    uint16_t pos = 0;
    uint8_t i;

    for (i = 0; i < GEOS_ICON_BYTES; i++) {
        uint8_t v = s_icon[i];
        out[pos++] = '0';
        out[pos++] = 'x';
        out[pos++] = hex[(v >> 4) & 0x0F];
        out[pos++] = hex[v & 0x0F];
        if (i + 1 < GEOS_ICON_BYTES) out[pos++] = ',';
        if ((i % 12) == 11 || i + 1 == GEOS_ICON_BYTES) {
            out[pos++] = '\n';
        } else if ((i % 3) == 2) {
            out[pos++] = ' ';
        }
    }
    if (g_api->scrap_write_text((const char __far *)out, pos) != 0) return -1;
    s_cpy(s_status, "Exported C hex (63 bytes) to TEXT.SCR!");
    return 0;
}

/* =========================================================================
 * Authentic GEOS Menus (geos | file | edit | tools | presets)
 * ========================================================================= */
#define CMD_ABOUT       101
#define CMD_QUIT        102

#define CMD_FILE_NEW    201
#define CMD_FILE_OPEN   202
#define CMD_FILE_STAMP  203
#define CMD_FILE_SAVEAS 204

#define CMD_EDIT_UNDO   301
#define CMD_EDIT_COPYP  302
#define CMD_EDIT_PASTEP 303
#define CMD_EDIT_CHEX   304

#define CMD_TOOL_CLEAR  401
#define CMD_TOOL_INVERT 402
#define CMD_TOOL_BORDER 403
#define CMD_TOOL_FLIPH  404
#define CMD_TOOL_FLIPV  405
#define CMD_TOOL_SHL    406
#define CMD_TOOL_SHR    407
#define CMD_TOOL_SHU    408
#define CMD_TOOL_SHD    409

#define CMD_PRE_BASE    500

static const geos_fmenu_item_t s_m_app[] = {
    { "About geoIcon",      CMD_ABOUT,       1 },
    { 0,                    0,               0 },
    { "Quit to deskTop",    CMD_QUIT,        1 }
};

static const geos_fmenu_item_t s_m_file[] = {
    { "New Blank Icon",     CMD_FILE_NEW,    1 },
    { "Load .VLR Icon...",  CMD_FILE_OPEN,   1 },
    { "Stamp to .VLR",      CMD_FILE_STAMP,  1 },
    { "Stamp As .VLR...",   CMD_FILE_SAVEAS, 1 },
    { 0,                    0,               0 },
    { "Quit to deskTop",    CMD_QUIT,        1 }
};

static const geos_fmenu_item_t s_m_edit[] = {
    { "Undo       (Ctrl+Z)", CMD_EDIT_UNDO,   1 },
    { 0,                     0,               0 },
    { "Copy Photo (Ctrl+C)", CMD_EDIT_COPYP,  1 },
    { "Paste Photo(Ctrl+V)", CMD_EDIT_PASTEP, 1 },
    { 0,                     0,               0 },
    { "Export C Hex (Ctrl+H)",CMD_EDIT_CHEX,  1 }
};

static const geos_fmenu_item_t s_m_tools[] = {
    { "Clear All",          CMD_TOOL_CLEAR,  1 },
    { "Invert Pixels",      CMD_TOOL_INVERT, 1 },
    { "Draw 1px Border",    CMD_TOOL_BORDER, 1 },
    { 0,                    0,               0 },
    { "Flip Horizontal",    CMD_TOOL_FLIPH,  1 },
    { "Flip Vertical",      CMD_TOOL_FLIPV,  1 },
    { 0,                    0,               0 },
    { "Shift Left",         CMD_TOOL_SHL,    1 },
    { "Shift Right",        CMD_TOOL_SHR,    1 },
    { "Shift Up",           CMD_TOOL_SHU,    1 },
    { "Shift Down",         CMD_TOOL_SHD,    1 }
};

static const geos_fmenu_item_t s_m_presets[] = {
    { "File Document",      CMD_PRE_BASE + ICON_FILE,   1 },
    { "Folder",             CMD_PRE_BASE + ICON_FOLDER, 1 },
    { "Application",        CMD_PRE_BASE + ICON_APP,    1 },
    { "CP/M 80 Chip",       CMD_PRE_BASE + ICON_CPM,    1 },
    { "BASIC Program",      CMD_PRE_BASE + ICON_BASIC,  1 },
    { "Text File",          CMD_PRE_BASE + ICON_TEXT,   1 },
    { "Source Code",        CMD_PRE_BASE + ICON_SOURCE, 1 },
    { "VLIR Document",      CMD_PRE_BASE + ICON_VLIR,   1 },
    { "Music / IMF",        CMD_PRE_BASE + ICON_MUSIC,  1 },
    { "Desk Accessory",     CMD_PRE_BASE + ICON_DA,     1 }
};

#define MENU_COUNT 5
static geos_fmenu_t s_menus[MENU_COUNT] = {
    { "geos",    0, 0,  3, s_m_app     },
    { "file",    0, 0,  6, s_m_file    },
    { "edit",    0, 0,  6, s_m_edit    },
    { "tools",   0, 0, 11, s_m_tools   },
    { "presets", 0, 0, 10, s_m_presets }
};

/* =========================================================================
 * Chrome, Magnified Grid & 1:1 Preview Renderers
 * ========================================================================= */
static const char *doc_title_short(void) {
    const char *p = s_doc_path, *last = s_doc_path;
    if (!s_doc_path[0]) return "Untitled Icon";
    while (*p) {
        if (*p == '/' || *p == ':') last = p + 1;
        p++;
    }
    return last[0] ? last : "Untitled Icon";
}

static void draw_top_bar_chrome(void) {
    int16_t menu_end, y;
    uint8_t i;

    g_api->menu_draw_bar(s_menus, MENU_COUNT, -1);
    for (i = 1; i < MENU_COUNT; i++) {
        int16_t dx = s_menus[i].x - 1;
        for (y = 2; y < GEOS_MENU_BAR_H - 2; y += 2) g_api->putpixel(dx, y, 0);
    }
    menu_end = s_menus[MENU_COUNT - 1].x + s_menus[MENU_COUNT - 1].w + 2;
    g_api->vline(menu_end, 0, GEOS_MENU_BAR_H, 0);
    if (menu_end + 1 < 570) {
        g_api->rect_fill(menu_end + 1, 0, 570 - (menu_end + 1), GEOS_MENU_BAR_H, PAT_GRAY50);
    }

    /* Chamfered striped document title tab */
    {
        int16_t tx = 368, tw = 196, ty = 1, th = 13;
        char tbuf[32];
        int16_t lw, lx;

        s_ncpy(tbuf, doc_title_short(), sizeof(tbuf) - 2);
        if (s_dirty) s_cat(tbuf, "*");
        lw = g_api->text_width(tbuf);
        lx = tx + ((tw - lw) >> 1);

        g_api->rect_fill(tx + 2, ty + 1, tw - 4, th - 1, PAT_WHITE);
        g_api->hline(tx + 3, ty, tw - 6, 0);
        g_api->putpixel(tx + 2, ty + 1, 0); g_api->putpixel(tx + 1, ty + 2, 0);
        g_api->putpixel(tx + tw - 3, ty + 1, 0); g_api->putpixel(tx + tw - 2, ty + 2, 0);
        g_api->vline(tx, ty + 3, th - 3, 0);
        g_api->vline(tx + tw - 1, ty + 3, th - 3, 0);
        for (y = ty + 2; y < ty + th; y += 2) {
            int16_t inset = (y == ty + 2) ? 2 : 1;
            g_api->hline(tx + inset, y, tw - (inset << 1), 0);
        }
        g_api->rect_fill(lx - 8, ty + 2, lw + 16, th - 3, PAT_WHITE);
        g_api->draw_text_clip(lx, ty + 3, tw - 20, tbuf, 0);
    }
}

static void draw_grid_cell(uint8_t gx, uint8_t gy) {
    int16_t px = GRID_X + (int16_t)gx * CELL_W;
    int16_t py = GRID_Y + (int16_t)gy * CELL_H;
    uint8_t on = icon_get(gx, gy);
    g_api->rect_fill(px + 1, py + 1, CELL_W - 1, CELL_H - 1, on ? PAT_BLACK : PAT_WHITE);
}

static void draw_previews(void) {
    /* Preview card (x=372..627, y=22..79) */
    g_api->rect_fill(372, 22, 256, 58, PAT_WHITE);
    g_api->rect_frame(372, 22, 256, 58, 0);
    g_api->draw_text_clip(380, 26, 200, "1:1 deskTop Preview (24x21)", 0);
    g_api->hline(374, 36, 252, 0);

    /* Normal icon */
    g_api->draw_icon(432, 42, (const uint8_t __far *)s_icon, "Normal", 0);
    /* Selected (inverted) icon */
    g_api->draw_icon(540, 42, (const uint8_t __far *)s_icon, "Selected", 1);
    g_api->dirty_add(372, 22, 256, 58);
}

static void draw_grid_full(void) {
    uint8_t gx, gy;
    int16_t x, y;

    g_api->rect_fill(GRID_X, GRID_Y, GRID_W + 1, GRID_H + 1, PAT_WHITE);
    for (gy = 0; gy < ICON_H; gy++) {
        for (gx = 0; gx < ICON_W; gx++) {
            if (icon_get(gx, gy)) draw_grid_cell(gx, gy);
        }
    }
    /* Dotted gridlines with solid byte-boundary dividers at x = 8, 16 */
    for (gx = 0; gx <= ICON_W; gx++) {
        x = GRID_X + (int16_t)gx * CELL_W;
        if (gx == 0 || gx == ICON_W || gx == 8 || gx == 16) {
            g_api->vline(x, GRID_Y, GRID_H + 1, 0);
        } else {
            for (y = GRID_Y; y <= GRID_Y + GRID_H; y += 2) {
                uint16_t off = (uint16_t)(((uint16_t)y << 6) + ((uint16_t)y << 4) + ((uint16_t)x >> 3));
                s_fb[off] &= (uint8_t)~(0x80 >> (x & 7));
            }
        }
    }
    for (gy = 0; gy <= ICON_H; gy++) {
        y = GRID_Y + (int16_t)gy * CELL_H;
        if (gy == 0 || gy == ICON_H) {
            g_api->hline(GRID_X, y, GRID_W + 1, 0);
        } else {
            uint16_t ro = (uint16_t)(((uint16_t)y << 6) + ((uint16_t)y << 4));
            for (x = GRID_X; x <= GRID_X + GRID_W; x += 2) {
                s_fb[ro + ((uint16_t)x >> 3)] &= (uint8_t)~(0x80 >> (x & 7));
            }
        }
    }
    /* Byte column labels under grid */
    g_api->draw_text_clip(GRID_X + 34,  GRID_Y + GRID_H + 4, 60, "Byte 0", 0);
    g_api->draw_text_clip(GRID_X + 146, GRID_Y + GRID_H + 4, 60, "Byte 1", 0);
    g_api->draw_text_clip(GRID_X + 258, GRID_Y + GRID_H + 4, 60, "Byte 2", 0);
    g_api->dirty_add(GRID_X, GRID_Y, GRID_W + 1, GRID_H + 15);
}

static void draw_tools_panel(void) {
    g_api->rect_fill(372, 86, 256, 94, PAT_WHITE);
    g_api->rect_frame(372, 86, 256, 94, 0);

    /* Row 1: Undo, Clear, Invert, Border */
    g_api->draw_button(380,  93, 56, 16, "Undo",   0);
    g_api->draw_button(442,  93, 56, 16, "Clear",  0);
    g_api->draw_button(504,  93, 56, 16, "Invert", 0);
    g_api->draw_button(566,  93, 54, 16, "Border", 0);

    /* Row 2: Flip H, Flip V, Shift L, Shift R */
    g_api->draw_button(380, 114, 56, 16, "Flip H", 0);
    g_api->draw_button(442, 114, 56, 16, "Flip V", 0);
    g_api->draw_button(504, 114, 56, 16, "< Left", 0);
    g_api->draw_button(566, 114, 54, 16, "Right>", 0);

    /* Row 3: Shift U, Shift D, Copy Photo, Export C Hex */
    g_api->draw_button(380, 135, 56, 16, "^ Up",   0);
    g_api->draw_button(442, 135, 56, 16, "v Down", 0);
    g_api->draw_button(504, 135, 56, 16, "Photo",  0);
    g_api->draw_button(566, 135, 54, 16, "C Hex",  0);

    /* Row 4: Load .VLR, Stamp .VLR */
    g_api->draw_button(380, 157, 118, 17, "Load .VLR Icon...",  0);
    g_api->draw_button(504, 157, 116, 17, "Stamp to .VLR...",   1);
}

static void draw_bottom_bar(void) {
    char info[80], nb[8];
    g_api->rect_fill(0, BOT_Y, GEOS_W, BOT_H, PAT_WHITE);
    g_api->hline(0, BOT_Y, GEOS_W, 0);

    s_cpy(info, "XY: ");
    u16_str(s_hover_x, nb); s_cat(info, nb);
    s_cat(info, ",");
    u16_str(s_hover_y, nb); s_cat(info, nb);
    s_cat(info, "  |  ");
    s_cat(info, s_status[0] ? s_status : "L-Click=Draw  R-Click=Erase  Ctrl+H=C Hex");
    g_api->draw_text_clip(8, BOT_Y + 3, GEOS_W - 16, info, 0);
}

static void draw_all(void) {
    g_api->rect_fill(0, GEOS_MENU_BAR_H, GEOS_W, BOT_Y - GEOS_MENU_BAR_H, PAT_GRAY50);
    draw_top_bar_chrome();
    draw_grid_full();
    draw_previews();
    draw_tools_panel();
    draw_bottom_bar();
    g_api->bg_capture_all();
    g_api->flush();
}

/* =========================================================================
 * Command Dispatcher
 * ========================================================================= */
static int dispatch_cmd(uint16_t cmd) {
    if (cmd >= CMD_PRE_BASE && cmd < CMD_PRE_BASE + ICON_COUNT) {
        static const char *pnames[ICON_COUNT] = {
            "File", "Folder", "App", "CP/M 80", "BASIC",
            "Text", "Source", "VLIR", "Music", "DA"
        };
        uint8_t id = (uint8_t)(cmd - CMD_PRE_BASE);
        load_preset(id, pnames[id]);
        draw_all();
        return 0;
    }

    switch (cmd) {
    case CMD_ABOUT:
        g_api->dlg_alert("About geoIcon",
                         "hobbyOS GEOS 24x21 Icon Editor (INT 0x60)",
                         "Edit .VLR Icons | PHOTO.SCR | C Hex -> TEXT.SCR");
        break;
    case CMD_QUIT:
        return 1;
    case CMD_FILE_NEW:
        s_doc_path[0] = '\0';
        op_clear();
        draw_all();
        break;
    case CMD_FILE_OPEN:
        {
            char p[80];
            if (s_doc_path[0]) s_ncpy(p, s_doc_path, sizeof(p));
            else geos_path("BUDGET.VLR", p, sizeof(p));
            if (g_api->dlg_input("Load .VLR Icon", "VLIR (.VLR) path:", p, sizeof(p)) && p[0]) {
                if (load_vlir_icon(p) == 0) draw_all();
                else g_api->dlg_alert("Load Failed", "Not a valid .VLR file:", p);
            }
        }
        break;
    case CMD_FILE_STAMP:
        if (!s_doc_path[0]) {
            return dispatch_cmd(CMD_FILE_SAVEAS);
        }
        if (stamp_vlir_icon(s_doc_path) == 0) {
            draw_all();
            g_api->dlg_alert("Stamped", "Updated 24x21 icon in:", s_doc_path);
        } else g_api->dlg_alert("Stamp Failed", "Could not write file:", s_doc_path);
        break;
    case CMD_FILE_SAVEAS:
        {
            char p[80];
            if (s_doc_path[0]) s_ncpy(p, s_doc_path, sizeof(p));
            else geos_path("CUSTOM.VLR", p, sizeof(p));
            if (g_api->dlg_input("Stamp to .VLR", "Target .VLR path:", p, sizeof(p)) && p[0]) {
                if (stamp_vlir_icon(p) == 0) {
                    draw_all();
                    g_api->dlg_alert("Stamped", "Saved 24x21 icon into:", p);
                } else g_api->dlg_alert("Stamp Failed", "Could not write file:", p);
            }
        }
        break;
    case CMD_EDIT_UNDO:   do_undo(); draw_all(); break;
    case CMD_EDIT_COPYP:
        if (copy_to_photo_scrap() == 0) {
            draw_bottom_bar(); g_api->flush();
            g_api->dlg_alert("Photo Scrap", "Copied 24x21 icon to PHOTO.SCR.", 0);
        }
        break;
    case CMD_EDIT_PASTEP:
        if (paste_from_photo_scrap() == 0) draw_all();
        else g_api->dlg_alert("Photo Scrap", "PHOTO.SCR is empty or invalid.", 0);
        break;
    case CMD_EDIT_CHEX:
        if (export_c_hex_to_text_scrap() == 0) {
            draw_bottom_bar(); g_api->flush();
            g_api->dlg_alert("C Hex Exported", "Wrote 63-byte C hex array to TEXT.SCR.",
                             "Open NotePad or geoWrite to paste.");
        }
        break;
    case CMD_TOOL_CLEAR:  op_clear();        draw_all(); break;
    case CMD_TOOL_INVERT: op_invert();       draw_all(); break;
    case CMD_TOOL_BORDER: op_border();       draw_all(); break;
    case CMD_TOOL_FLIPH:  op_flip_h();       draw_all(); break;
    case CMD_TOOL_FLIPV:  op_flip_v();       draw_all(); break;
    case CMD_TOOL_SHL:    op_shift(-1,  0);  draw_all(); break;
    case CMD_TOOL_SHR:    op_shift( 1,  0);  draw_all(); break;
    case CMD_TOOL_SHU:    op_shift( 0, -1);  draw_all(); break;
    case CMD_TOOL_SHD:    op_shift( 0,  1);  draw_all(); break;
    }
    return 0;
}

/* =========================================================================
 * Entry Point
 * ========================================================================= */
void app_main(void) {
    const char *args = os_get_args();
#ifdef GEOS_SELF_TEST
    uint8_t self_test = 0;
#endif

    g_api = geos_api_connect();
    if (!g_api) {
        os_puts("GEOICON.GEO requires hobbyOS GEOS (run 'geos').\n");
        os_exit(1);
    }
    s_fb = g_api->fb_ptr();

#ifdef GEOS_SELF_TEST
    if (args && args[0] == '/' && (args[1] == 't' || args[1] == 'T')) {
        self_test = 1;
        load_preset(ICON_CPM, "CP/M 80");
    } else
#endif
    if (args && args[0]) {
        if (load_vlir_icon(args) != 0) load_preset(ICON_VLIR, "VLIR");
    } else {
        load_preset(ICON_CPM, "CP/M 80");
        s_dirty = 0;
    }

    g_api->menu_layout(s_menus, MENU_COUNT);
    draw_all();
    g_api->cursor_show();

#ifdef GEOS_SELF_TEST
    if (self_test) {
        char tp[80];
        uint16_t pw = 0, ph = 0;
        int rd;

        /* 1. Verify transform & Undo */
        op_invert();
        do_undo();
        if (s_icon[5 * 3 + 1] != 0x71 || s_icon[5 * 3 + 2] != 0xCE) {
            os_puts("GEOICON TEST FAIL: ICON_CPM / undo\n");
            g_api->app_exit(1);
        }
        /* 2. Verify C Hex export to TEXT.SCR */
        if (export_c_hex_to_text_scrap() != 0) {
            os_puts("GEOICON TEST FAIL: C hex export\n");
            g_api->app_exit(2);
        }
        rd = g_api->scrap_read_text((char __far *)s_io_buf, sizeof(s_io_buf) - 1);
        if (rd < 300 || s_io_buf[0] != '0' || s_io_buf[1] != 'x') {
            os_puts("GEOICON TEST FAIL: C hex readback\n");
            g_api->app_exit(3);
        }
        /* 3. Verify PHOTO.SCR round-trip */
        if (copy_to_photo_scrap() != 0 ||
            g_api->scrap_read_photo(&pw, &ph, (uint8_t __far *)s_io_buf, sizeof(s_io_buf)) != GEOS_ICON_BYTES ||
            pw != ICON_W || ph != ICON_H) {
            os_puts("GEOICON TEST FAIL: PHOTO.SCR\n");
            g_api->app_exit(4);
        }
        /* 4. Verify .VLR stamp & reload */
        geos_path("ICTEST.VLR", tp, sizeof(tp));
        if (stamp_vlir_icon(tp) != 0) {
            os_puts("GEOICON TEST FAIL: stamp VLIR\n");
            g_api->app_exit(5);
        }
        op_clear();
        if (load_vlir_icon(tp) != 0 || s_icon[5 * 3 + 1] != 0x71) {
            os_file_delete(tp);
            os_puts("GEOICON TEST FAIL: load VLIR\n");
            g_api->app_exit(6);
        }
        os_file_delete(tp);

        os_puts("GEOICON SELF-TEST: GRID + C-HEX + PHOTO + VLIR STAMP PASS!\n");
        g_api->cursor_hide();
        g_api->app_exit(0);
    }
#endif

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0, rclick = 0, btns = 0;
        int16_t mx = 0, my = 0;

        g_api->input_poll(&key, &click, &rclick, &mx, &my, &btns);

        if (key == KEY_ESC) break;
        if (key == KEY_F10) {
            uint16_t cmd = g_api->menu_track(s_menus, MENU_COUNT, 0);
            draw_top_bar_chrome(); g_api->flush();
            if (cmd && dispatch_cmd(cmd)) break;
        } else if (key == KEY_CTRL_C) { dispatch_cmd(CMD_EDIT_COPYP); }
        else if (key == KEY_CTRL_V)   { dispatch_cmd(CMD_EDIT_PASTEP); }
        else if (key == 8)            { dispatch_cmd(CMD_EDIT_CHEX); } /* Ctrl+H */
        else if (key == 26)           { dispatch_cmd(CMD_EDIT_UNDO); } /* Ctrl+Z */

        /* Right-click erase inside grid */
        if (rclick && pt_in(mx, my, GRID_X, GRID_Y, GRID_W, GRID_H)) {
            uint8_t gx = (uint8_t)((mx - GRID_X) / CELL_W);
            uint8_t gy = (uint8_t)((my - GRID_Y) / CELL_H);
            if (gx < ICON_W && gy < ICON_H) {
                save_undo();
                icon_set(gx, gy, 0);
                s_hover_x = gx; s_hover_y = gy;
                s_dirty = 1;
                draw_grid_cell(gx, gy);
                draw_previews();
                draw_bottom_bar();
                g_api->flush();
                while (g_api->has_hw_mouse && (btns & 2)) {
                    g_api->input_poll(0, 0, 0, &mx, &my, &btns);
                    if (pt_in(mx, my, GRID_X, GRID_Y, GRID_W, GRID_H)) {
                        uint8_t nx = (uint8_t)((mx - GRID_X) / CELL_W);
                        uint8_t ny = (uint8_t)((my - GRID_Y) / CELL_H);
                        if (nx < ICON_W && ny < ICON_H && (nx != gx || ny != gy)) {
                            gx = nx; gy = ny;
                            icon_set(gx, gy, 0);
                            s_hover_x = gx; s_hover_y = gy;
                            draw_grid_cell(gx, gy);
                            draw_previews();
                            draw_bottom_bar();
                            g_api->flush();
                        }
                    }
                }
                g_api->bg_capture_all();
            }
            continue;
        }

        if (click) {
            /* 1. Top Menu Bar */
            if (my < GEOS_MENU_BAR_H) {
                uint8_t i;
                for (i = 0; i < MENU_COUNT; i++) {
                    if (mx >= s_menus[i].x && mx < s_menus[i].x + s_menus[i].w) {
                        uint16_t cmd = g_api->menu_track(s_menus, MENU_COUNT, (int8_t)i);
                        draw_top_bar_chrome(); g_api->flush();
                        if (cmd && dispatch_cmd(cmd)) goto quit_icon;
                        break;
                    }
                }
                continue;
            }
            /* 2. Magnified 24x21 Pixel Grid (toggle/paint drag) */
            if (pt_in(mx, my, GRID_X, GRID_Y, GRID_W, GRID_H)) {
                uint8_t gx = (uint8_t)((mx - GRID_X) / CELL_W);
                uint8_t gy = (uint8_t)((my - GRID_Y) / CELL_H);
                if (gx < ICON_W && gy < ICON_H) {
                    uint8_t paint_val = (uint8_t)(icon_get(gx, gy) ? 0 : 1);
                    save_undo();
                    icon_set(gx, gy, paint_val);
                    s_hover_x = gx; s_hover_y = gy;
                    s_dirty = 1;
                    draw_grid_cell(gx, gy);
                    draw_previews();
                    draw_bottom_bar();
                    g_api->flush();
                    while (g_api->has_hw_mouse && (btns & 1)) {
                        g_api->input_poll(0, 0, 0, &mx, &my, &btns);
                        if (pt_in(mx, my, GRID_X, GRID_Y, GRID_W, GRID_H)) {
                            uint8_t nx = (uint8_t)((mx - GRID_X) / CELL_W);
                            uint8_t ny = (uint8_t)((my - GRID_Y) / CELL_H);
                            if (nx < ICON_W && ny < ICON_H && (nx != gx || ny != gy)) {
                                gx = nx; gy = ny;
                                icon_set(gx, gy, paint_val);
                                s_hover_x = gx; s_hover_y = gy;
                                draw_grid_cell(gx, gy);
                                draw_previews();
                                draw_bottom_bar();
                                g_api->flush();
                            }
                        }
                    }
                    g_api->bg_capture_all();
                }
                continue;
            }
            /* 3. Right-hand Tools Panel */
            if (pt_in(mx, my, 372, 86, 256, 94)) {
                if (pt_in(mx, my, 380,  93, 56, 16)) dispatch_cmd(CMD_EDIT_UNDO);
                else if (pt_in(mx, my, 442,  93, 56, 16)) dispatch_cmd(CMD_TOOL_CLEAR);
                else if (pt_in(mx, my, 504,  93, 56, 16)) dispatch_cmd(CMD_TOOL_INVERT);
                else if (pt_in(mx, my, 566,  93, 54, 16)) dispatch_cmd(CMD_TOOL_BORDER);
                else if (pt_in(mx, my, 380, 114, 56, 16)) dispatch_cmd(CMD_TOOL_FLIPH);
                else if (pt_in(mx, my, 442, 114, 56, 16)) dispatch_cmd(CMD_TOOL_FLIPV);
                else if (pt_in(mx, my, 504, 114, 56, 16)) dispatch_cmd(CMD_TOOL_SHL);
                else if (pt_in(mx, my, 566, 114, 54, 16)) dispatch_cmd(CMD_TOOL_SHR);
                else if (pt_in(mx, my, 380, 135, 56, 16)) dispatch_cmd(CMD_TOOL_SHU);
                else if (pt_in(mx, my, 442, 135, 56, 16)) dispatch_cmd(CMD_TOOL_SHD);
                else if (pt_in(mx, my, 504, 135, 56, 16)) dispatch_cmd(CMD_EDIT_COPYP);
                else if (pt_in(mx, my, 566, 135, 54, 16)) dispatch_cmd(CMD_EDIT_CHEX);
                else if (pt_in(mx, my, 380, 157, 118, 17)) dispatch_cmd(CMD_FILE_OPEN);
                else if (pt_in(mx, my, 504, 157, 116, 17)) dispatch_cmd(CMD_FILE_SAVEAS);
                continue;
            }
        }
    }

quit_icon:
    g_api->cursor_hide();
    g_api->app_exit(0);
}
