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
 * Authentic C64 GEOS geoPaint-inspired 1-bit Paint Studio running on the
 * resident INT 0x60 GEOS API.
 * Features:
 * - Authentic C64 geoPaint chrome: framed menu bar with dashed dividers,
 *   striped GEOS document title tab, 2x7 pixel-art toolbox + pattern/Undo
 *   buttons, beveled active pattern preview, and context-sensitive bottom tray
 * - 14 Tools: Move/Paste, Marquee Select, Flood Fill, Airbrush/Spray Can,
 *   Ruler Line, Free Line, Paintbrush (5 shapes), 1px Pencil, Eraser,
 *   Styled Text, Empty/Filled Rectangle, Empty/Filled Ellipse
 * - 16 classic GEOS/MacPaint 8x8 fill patterns + 1-level instant Undo
 * - Loadable .FNT fonts (BSW, Roma, Mono, Title) + 6 text styles
 *   (plain, bold, italics, underline, outline, reverse)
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

/* =========================================================================
 * Canvas & Chrome Geometry (640x200 1-bit GEOS framebuffer)
 * ========================================================================= */
#define CV_X        64
#define CV_Y        16
#define CV_W        568
#define CV_H        144
#define CV_STRIDE   71      /* 568 / 8 */
#define CV_STRIP_H  36      /* 4 VLIR strips * 36 rows = 144 rows (2,556 B/strip) */
#define CV_STRIP_B  (CV_STRIDE * CV_STRIP_H)
#define CV_TOTAL_B  (CV_STRIDE * CV_H)

/* Left Toolbox Geometry */
#define TB_X        4
#define TB_Y        15
#define TB_W        55      /* 1 + 26 + 1 + 26 + 1 */
#define TB_CELL_W   26
#define TB_CELL_H   16
#define TB_ROWS     7
#define TB_PAT_Y    (TB_Y + 1 + TB_ROWS * (TB_CELL_H + 1))        /* 135 */
#define TB_UNDO_Y   (TB_PAT_Y + 15)                               /* 150 */
#define TB_H        (TB_UNDO_Y + 14 - TB_Y + 1)                   /* 150 (y=15..164) */

/* Bottom-Left Beveled Active Pattern Preview Box */
#define PV_X        4
#define PV_Y        167
#define PV_W        55
#define PV_H        30

/* Bottom Floating Context Tray */
#define TRAY_X      63
#define TRAY_Y      166
#define TRAY_W      570
#define TRAY_H      31

/* =========================================================================
 * 14 Classic geoPaint Tools (2 columns x 7 rows, matching C64 geoPaint)
 * ========================================================================= */
#define TOOL_MOVE    0
#define TOOL_SELECT  1
#define TOOL_FILL    2
#define TOOL_SPRAY   3
#define TOOL_RULER   4
#define TOOL_LINE    5
#define TOOL_BRUSH   6
#define TOOL_PEN     7
#define TOOL_ERASE   8
#define TOOL_TEXT    9
#define TOOL_BOX     10
#define TOOL_FBOX    11
#define TOOL_CIRCLE  12
#define TOOL_FCIRCLE 13
#define TOOL_COUNT   14

/* 14 x (20x12) 1-bit pixel-art tool icons (3 bytes/row * 12 rows = 36 B each)
 * Bit=1 is black ink, Bit=0 is white paper (MSB left, 20 bits per row). */
static const uint8_t s_tool_icons[TOOL_COUNT][36] = {
    /* 0: TOOL_MOVE (4-way directional arrows) */
    {
        0x00,0x60,0x00, 0x00,0xF0,0x00, 0x01,0xF8,0x00, 0x00,0x60,0x00,
        0x18,0x61,0x80, 0x3F,0xFF,0xC0, 0x3F,0xFF,0xC0, 0x18,0x61,0x80,
        0x00,0x60,0x00, 0x01,0xF8,0x00, 0x00,0xF0,0x00, 0x00,0x60,0x00
    },
    /* 1: TOOL_SELECT (dashed marquee box) */
    {
        0x00,0x00,0x00, 0x3B,0x6D,0xC0, 0x20,0x00,0x40, 0x00,0x00,0x00,
        0x20,0x00,0x40, 0x20,0x00,0x40, 0x00,0x00,0x00, 0x20,0x00,0x40,
        0x20,0x00,0x40, 0x00,0x00,0x00, 0x3B,0x6D,0xC0, 0x00,0x00,0x00
    },
    /* 2: TOOL_FILL (classic geoPaint dripping faucet / bucket) */
    {
        0x07,0x80,0x00, 0x03,0x00,0x00, 0x3F,0xF0,0x00, 0x3F,0xF8,0x00,
        0x3F,0xFC,0x00, 0x00,0x1C,0x00, 0x00,0x1C,0x00, 0x00,0x08,0x00,
        0x00,0x1C,0x00, 0x00,0x3E,0x00, 0x00,0x3E,0x00, 0x00,0x1C,0x00
    },
    /* 3: TOOL_SPRAY (airbrush / spray can with mist) */
    {
        0x00,0x4A,0x20, 0x01,0x24,0x90, 0x00,0x92,0x40, 0x06,0x49,0x20,
        0x0F,0x00,0x00, 0x1F,0x80,0x00, 0x10,0x80,0x00, 0x17,0x80,0x00,
        0x17,0x80,0x00, 0x10,0x80,0x00, 0x1F,0x80,0x00, 0x00,0x00,0x00
    },
    /* 4: TOOL_RULER (ruler with tick marks for constrained lines) */
    {
        0x00,0x00,0x00, 0x00,0x00,0x00, 0x7F,0xFF,0xE0, 0x44,0x44,0x20,
        0x44,0x44,0x20, 0x55,0x55,0xA0, 0x40,0x00,0x20, 0x40,0x00,0x20,
        0x7F,0xFF,0xE0, 0x00,0x00,0x00, 0x00,0x00,0x00, 0x00,0x00,0x00
    },
    /* 5: TOOL_LINE (diagonal line) */
    {
        0x00,0x00,0x00, 0x30,0x00,0x00, 0x18,0x00,0x00, 0x0C,0x00,0x00,
        0x06,0x00,0x00, 0x03,0x00,0x00, 0x01,0x80,0x00, 0x00,0xC0,0x00,
        0x00,0x60,0x00, 0x00,0x30,0x00, 0x00,0x18,0x00, 0x00,0x00,0x00
    },
    /* 6: TOOL_BRUSH (angled artist paintbrush) */
    {
        0x00,0x03,0x80, 0x00,0x07,0xC0, 0x00,0x0F,0x80, 0x00,0x1F,0x00,
        0x00,0x3E,0x00, 0x00,0x7C,0x00, 0x00,0xF8,0x00, 0x03,0xF0,0x00,
        0x07,0xE0,0x00, 0x0F,0x80,0x00, 0x1F,0x00,0x00, 0x3C,0x00,0x00
    },
    /* 7: TOOL_PEN (angled pencil with tip) */
    {
        0x00,0x01,0xC0, 0x00,0x03,0xE0, 0x00,0x07,0x40, 0x00,0x0E,0x80,
        0x00,0x1D,0x00, 0x00,0x3A,0x00, 0x00,0x74,0x00, 0x00,0xE8,0x00,
        0x01,0xD0,0x00, 0x03,0xA0,0x00, 0x07,0x80,0x00, 0x0E,0x00,0x00
    },
    /* 8: TOOL_ERASE (angled block eraser) */
    {
        0x00,0x00,0x00, 0x00,0x0F,0x80, 0x00,0x1F,0xC0, 0x00,0x3F,0xE0,
        0x00,0x7F,0xC0, 0x00,0xFF,0x80, 0x01,0xDF,0x00, 0x03,0x9E,0x00,
        0x07,0x1C,0x00, 0x0E,0x38,0x00, 0x07,0xF0,0x00, 0x00,0x00,0x00
    },
    /* 9: TOOL_TEXT (classic serif 'T') */
    {
        0x00,0x00,0x00, 0x1F,0xFF,0x80, 0x1F,0xFF,0x80, 0x18,0x61,0x80,
        0x10,0x60,0x80, 0x00,0x60,0x00, 0x00,0x60,0x00, 0x00,0x60,0x00,
        0x00,0x60,0x00, 0x00,0x60,0x00, 0x03,0xFC,0x00, 0x00,0x00,0x00
    },
    /* 10: TOOL_BOX (empty rectangle) */
    {
        0x00,0x00,0x00, 0x3F,0xFF,0xC0, 0x20,0x00,0x40, 0x20,0x00,0x40,
        0x20,0x00,0x40, 0x20,0x00,0x40, 0x20,0x00,0x40, 0x20,0x00,0x40,
        0x20,0x00,0x40, 0x20,0x00,0x40, 0x3F,0xFF,0xC0, 0x00,0x00,0x00
    },
    /* 11: TOOL_FBOX (filled hatched rectangle) */
    {
        0x00,0x00,0x00, 0x3F,0xFF,0xC0, 0x2A,0xAA,0xC0, 0x35,0x55,0x40,
        0x2A,0xAA,0xC0, 0x35,0x55,0x40, 0x2A,0xAA,0xC0, 0x35,0x55,0x40,
        0x2A,0xAA,0xC0, 0x35,0x55,0x40, 0x3F,0xFF,0xC0, 0x00,0x00,0x00
    },
    /* 12: TOOL_CIRCLE (empty ellipse) */
    {
        0x00,0x00,0x00, 0x07,0xFE,0x00, 0x18,0x01,0x80, 0x20,0x00,0x40,
        0x40,0x00,0x20, 0x40,0x00,0x20, 0x40,0x00,0x20, 0x40,0x00,0x20,
        0x20,0x00,0x40, 0x18,0x01,0x80, 0x07,0xFE,0x00, 0x00,0x00,0x00
    },
    /* 13: TOOL_FCIRCLE (filled hatched ellipse) */
    {
        0x00,0x00,0x00, 0x07,0xFE,0x00, 0x1A,0xAA,0x80, 0x35,0x55,0xC0,
        0x6A,0xAA,0xA0, 0x55,0x55,0x60, 0x6A,0xAA,0xA0, 0x55,0x55,0x60,
        0x35,0x55,0xC0, 0x1A,0xAA,0x80, 0x07,0xFE,0x00, 0x00,0x00,0x00
    }
};

/* =========================================================================
 * 16 Classic GEOS / MacPaint 8x8 Fill Patterns (bit=1 -> black ink)
 * ========================================================================= */
#define GPAT_COUNT 16

static const uint8_t s_pat8x8[GPAT_COUNT][8] = {
    { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF }, /* 0: Solid Black */
    { 0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00 }, /* 1: Solid White */
    { 0xAA,0x55,0xAA,0x55,0xAA,0x55,0xAA,0x55 }, /* 2: 50% Gray */
    { 0x88,0x00,0x22,0x00,0x88,0x00,0x22,0x00 }, /* 3: 25% Light Gray */
    { 0x77,0xFF,0xDD,0xFF,0x77,0xFF,0xDD,0xFF }, /* 4: 75% Dark Gray */
    { 0xAA,0xAA,0xAA,0xAA,0xAA,0xAA,0xAA,0xAA }, /* 5: Vertical Stripes */
    { 0xFF,0x00,0xFF,0x00,0xFF,0x00,0xFF,0x00 }, /* 6: Fine Horiz Stripes */
    { 0xFF,0xFF,0x00,0x00,0xFF,0xFF,0x00,0x00 }, /* 7: Wide Horiz Stripes */
    { 0x88,0x44,0x22,0x11,0x88,0x44,0x22,0x11 }, /* 8: Diagonal / */
    { 0x11,0x22,0x44,0x88,0x11,0x22,0x44,0x88 }, /* 9: Diagonal \ */
    { 0x81,0x42,0x24,0x18,0x18,0x24,0x42,0x81 }, /* 10: Crosshatch X */
    { 0xFF,0x80,0x80,0x80,0xFF,0x08,0x08,0x08 }, /* 11: Bricks */
    { 0xFF,0x80,0x80,0x80,0x80,0x80,0x80,0x80 }, /* 12: Square Grid */
    { 0x00,0x44,0x00,0x00,0x00,0x11,0x00,0x00 }, /* 13: Polka Dots */
    { 0xCC,0x66,0x33,0x99,0xCC,0x66,0x33,0x99 }, /* 14: Heavy Diagonal */
    { 0x81,0x42,0x3C,0x00,0x18,0x24,0xC3,0x00 }  /* 15: Scales / Waves */
};

/* =========================================================================
 * Loadable .FNT Font Subsystem (BSW, Roma, Mono, Title) + 6 Text Styles
 * ========================================================================= */
#define FONT_BSW    0
#define FONT_ROMA   1
#define FONT_MONO   2
#define FONT_TITLE  3
#define FONT_COUNT  4

#define TXT_BOLD      0x01
#define TXT_ITALIC    0x02
#define TXT_UNDER     0x04
#define TXT_OUTLINE   0x08
#define TXT_REVERSE   0x10

#pragma pack(push, 1)
typedef struct {
    char    magic[4];   /* "GFNT" */
    uint8_t height;
    uint8_t row_bytes;
    char    name[10];
    uint8_t widths[95];
} gfnt_hdr_t;
#pragma pack(pop)

static uint8_t s_fnt_small[3][1024];
static uint8_t s_fnt_title[2848];
static uint8_t s_fnt_loaded[FONT_COUNT];

static const char *s_fnt_paths[FONT_COUNT] = {
    "FONTS/BSW.FNT",
    "FONTS/ROMA.FNT",
    "FONTS/MONO.FNT",
    "FONTS/TITLE.FNT"
};
static const char *s_fnt_names[FONT_COUNT] = { "BSW", "Roma", "Mono", "Title" };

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

static uint8_t *get_font_buf(uint8_t idx) {
    if (idx >= FONT_COUNT) idx = 0;
    return (idx == FONT_TITLE) ? s_fnt_title : s_fnt_small[idx];
}

static void load_all_fonts(void) {
    uint8_t i;
    char fp[80];
    for (i = 0; i < FONT_COUNT; i++) {
        uint8_t *buf = get_font_buf(i);
        uint16_t cap = (i == FONT_TITLE) ? sizeof(s_fnt_title) : sizeof(s_fnt_small[0]);
        int n;
        geos_path(s_fnt_paths[i], fp, sizeof(fp));
        n = os_file_read(fp, buf, cap);
        if (n > (int)sizeof(gfnt_hdr_t) &&
            buf[0] == 'G' && buf[1] == 'F' && buf[2] == 'N' && buf[3] == 'T') {
            s_fnt_loaded[i] = 1;
        } else {
            s_fnt_loaded[i] = 0;
        }
    }
}

static uint8_t fnt_char_w(uint8_t fidx, char c, uint8_t style) {
    uint8_t w;
    if (fidx < FONT_COUNT && s_fnt_loaded[fidx]) {
        const gfnt_hdr_t *h = (const gfnt_hdr_t *)get_font_buf(fidx);
        uint8_t idx = (c >= 32 && c <= 126) ? (uint8_t)(c - 32) : 0;
        w = h->widths[idx];
    } else {
        w = (uint8_t)g_api->char_width(c);
    }
    if (style & TXT_BOLD)    w++;
    if (style & TXT_OUTLINE) w += 2;
    return w;
}

static uint8_t fnt_height(uint8_t fidx) {
    if (fidx < FONT_COUNT && s_fnt_loaded[fidx]) {
        const gfnt_hdr_t *h = (const gfnt_hdr_t *)get_font_buf(fidx);
        return h->height;
    }
    return 9;
}

static void fb_setpx(uint8_t __far *fb, int16_t x, int16_t y, uint8_t val) {
    uint16_t off = (uint16_t)((y << 6) + (y << 4) + (x >> 3));
    uint8_t mask = (uint8_t)(0x80 >> (x & 7));
    if (val) fb[off] |= mask;
    else     fb[off] &= (uint8_t)~mask;
}

/* Plot styled glyph either clipped to canvas (clip_cv=1) or anywhere on UI */
static void plot_glyph_px(uint8_t __far *fb, int16_t x, int16_t y, uint8_t ink, uint8_t clip_cv) {
    if (clip_cv) {
        if (x < CV_X || x >= CV_X + CV_W || y < CV_Y || y >= CV_Y + CV_H) return;
    } else {
        if (x < 0 || x >= GEOS_W || y < 0 || y >= GEOS_H) return;
    }
    fb_setpx(fb, x, y, ink);
}

static uint8_t glyph_bit(const uint8_t *g, uint8_t rb, uint8_t row, int16_t col, int16_t gw, uint8_t gh) {
    if (col < 0 || col >= gw || row >= gh) return 0;
    {
        uint16_t row_off = (uint16_t)row * rb;
        uint8_t byte_val = (col < 8) ? g[row_off] : ((rb > 1) ? g[row_off + 1] : 0);
        return (uint8_t)((byte_val & (0x80 >> (col & 7))) ? 1 : 0);
    }
}

static int16_t draw_styled_text(int16_t x, int16_t y, const char *s,
                                uint8_t fidx, uint8_t style, uint8_t clip_cv) {
    uint8_t __far *fb = g_api->fb_ptr();
    uint8_t fh = fnt_height(fidx);
    uint8_t fg = (style & TXT_REVERSE) ? 1 : 0;
    uint8_t bg = (style & TXT_REVERSE) ? 0 : 1;
    int16_t tw = 0, cx = x;
    const char *p;

    for (p = s; *p; p++) tw += (int16_t)fnt_char_w(fidx, *p, style);

    if (style & TXT_REVERSE) {
        int16_t rx, ry;
        for (ry = -1; ry <= (int16_t)fh; ry++) {
            for (rx = -2; rx < tw + 2; rx++) {
                plot_glyph_px(fb, x + rx, y + ry, bg, clip_cv);
            }
        }
    }

    if (fidx >= FONT_COUNT || !s_fnt_loaded[fidx]) {
        g_api->draw_text_clip(x, y, clip_cv ? (CV_X + CV_W - x) : (GEOS_W - x), s,
                              (uint8_t)((style & TXT_REVERSE) ? 1 : 0));
        return tw;
    }

    {
        const uint8_t *buf = get_font_buf(fidx);
        const gfnt_hdr_t *h = (const gfnt_hdr_t *)buf;
        const uint8_t *glyphs = buf + sizeof(gfnt_hdr_t);
        uint8_t rb = h->row_bytes;
        uint16_t gbytes = (uint16_t)h->height * rb;

        for (p = s; *p; p++) {
            uint8_t idx = (*p >= 32 && *p <= 126) ? (uint8_t)(*p - 32) : 0;
            uint8_t gw = h->widths[idx];
            const uint8_t *g = glyphs + (uint16_t)idx * gbytes;
            uint8_t adv = fnt_char_w(fidx, *p, style);
            uint8_t r;
            int16_t c;

            for (r = 0; r < h->height; r++) {
                int16_t slant = (style & TXT_ITALIC) ? (int16_t)((h->height - 1 - r) >> 2) : 0;
                for (c = 0; c < (int16_t)gw; c++) {
                    if (glyph_bit(g, rb, r, c, gw, h->height)) {
                        int16_t px = cx + c + slant;
                        int16_t py = y + r;
                        if (style & TXT_OUTLINE) {
                            plot_glyph_px(fb, px,     py - 1, fg, clip_cv);
                            plot_glyph_px(fb, px,     py + 1, fg, clip_cv);
                            plot_glyph_px(fb, px - 1, py,     fg, clip_cv);
                            plot_glyph_px(fb, px + 1, py,     fg, clip_cv);
                            if (style & TXT_BOLD) {
                                plot_glyph_px(fb, px + 2, py, fg, clip_cv);
                            }
                        } else {
                            plot_glyph_px(fb, px, py, fg, clip_cv);
                            if (style & TXT_BOLD) plot_glyph_px(fb, px + 1, py, fg, clip_cv);
                        }
                    }
                }
            }
            /* Hollow interior for outline style */
            if (style & TXT_OUTLINE) {
                for (r = 0; r < h->height; r++) {
                    int16_t slant = (style & TXT_ITALIC) ? (int16_t)((h->height - 1 - r) >> 2) : 0;
                    for (c = 0; c < (int16_t)gw; c++) {
                        if (glyph_bit(g, rb, r, c, gw, h->height)) {
                            plot_glyph_px(fb, cx + c + slant, y + r, bg, clip_cv);
                        }
                    }
                }
            }
            if (style & TXT_UNDER) {
                int16_t uy = y + h->height - 1;
                for (c = 0; c < (int16_t)adv; c++) {
                    plot_glyph_px(fb, cx + c, uy, fg, clip_cv);
                }
            }
            cx += adv;
        }
    }
    g_api->dirty_add(x - 2, y - 1, tw + 6, (int16_t)fh + 3);
    return tw;
}

/* =========================================================================
 * Menu Commands & Classic C64 geoPaint Menu Bar (5 Menus)
 * ========================================================================= */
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

#define CMD_BRUSH_0     401
#define CMD_BRUSH_1     402
#define CMD_BRUSH_2     403
#define CMD_BRUSH_3     404
#define CMD_BRUSH_4     405

#define CMD_FONT_BSW    501
#define CMD_FONT_ROMA   502
#define CMD_FONT_MONO   503
#define CMD_FONT_TITLE  504

static const geos_fmenu_item_t s_m_app[] = {
    { "About geoPaint", CMD_ABOUT,      1 },
    { 0,                0,              0 },
    { "Quit to deskTop",CMD_QUIT,       1 }
};

static const geos_fmenu_item_t s_m_file[] = {
    { "New",            CMD_FILE_NEW,    1 },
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
    { "Brush: 1px Dot",     CMD_BRUSH_0, 1 },
    { "Brush: 3x3 Square",  CMD_BRUSH_1, 1 },
    { "Brush: 5x5 Round",   CMD_BRUSH_2, 1 },
    { "Brush: 7x3 Wide",    CMD_BRUSH_3, 1 },
    { "Brush: 3x7 Tall",    CMD_BRUSH_4, 1 }
};

static const geos_fmenu_item_t s_m_fonts[] = {
    { "BSW (System)",   CMD_FONT_BSW,   1 },
    { "Roma (Serif)",   CMD_FONT_ROMA,  1 },
    { "Mono (Fixed)",   CMD_FONT_MONO,  1 },
    { "Title (14pt)",   CMD_FONT_TITLE, 1 }
};

#define MENU_COUNT 5
static geos_fmenu_t s_menus[MENU_COUNT] = {
    { "geos",    0, 0, 3, s_m_app   },
    { "file",    0, 0, 4, s_m_file  },
    { "edit",    0, 0, 8, s_m_edit  },
    { "options", 0, 0, 5, s_m_opt   },
    { "fonts",   0, 0, 4, s_m_fonts }
};

/* =========================================================================
 * Active Paint State & Buffers (all inside DGROUP, auto-swapped with task!)
 * ========================================================================= */
static uint8_t  s_tool  = TOOL_PEN;
static uint8_t  s_pat   = 0;        /* 0..15 into s_pat8x8 */
static uint8_t  s_brush = 2;        /* 0..4 brush shape */
static uint8_t  s_font  = FONT_BSW;
static uint8_t  s_style = 0;        /* bitmask of TXT_* */
static uint8_t  s_force_pat_tray = 0;
static uint16_t s_rng   = 0xACE1;   /* 16-bit LFSR for Spray Can */
static char     s_file_path[80];

/* 1-level Undo buffer (10,224 bytes) */
static uint8_t  s_undo_buf[CV_TOTAL_B];

/* Marquee selection box (canvas coordinates) */
static uint8_t  s_has_sel = 0;
static int16_t  s_sel_x = 0, s_sel_y = 0, s_sel_w = 0, s_sel_h = 0;

/* Scratch buffer for VLIR strip / PHOTO.SCR I/O (2,800 bytes) */
static uint8_t  s_strip_buf[2800];

/* 16-entry quarter-circle sin/cos table (0..255) for pure 16-bit ellipses */
static const uint8_t s_qcos[17] = {
    255, 254, 250, 244, 236, 225, 212, 197,
    180, 162, 142, 120,  98,  74,  50,  25, 0
};

/* =========================================================================
 * Canvas Undo, 16-Pattern & Drawing Primitives
 * ========================================================================= */
static void canvas_save_undo(void) {
    uint8_t __far *fb = g_api->fb_ptr();
    uint16_t y, x;
    for (y = 0; y < CV_H; y++) {
        uint16_t foff = (uint16_t)(((CV_Y + y) << 6) + ((CV_Y + y) << 4) + (CV_X >> 3));
        uint16_t uoff = (uint16_t)(y * CV_STRIDE);
        for (x = 0; x < CV_STRIDE; x++) s_undo_buf[uoff + x] = fb[foff + x];
    }
}

static void canvas_restore_undo(void) {
    uint8_t __far *fb = g_api->fb_ptr();
    uint16_t y, x;
    for (y = 0; y < CV_H; y++) {
        uint16_t foff = (uint16_t)(((CV_Y + y) << 6) + ((CV_Y + y) << 4) + (CV_X >> 3));
        uint16_t uoff = (uint16_t)(y * CV_STRIDE);
        for (x = 0; x < CV_STRIDE; x++) fb[foff + x] = s_undo_buf[uoff + x];
    }
    g_api->dirty_add(CV_X, CV_Y, CV_W, CV_H);
    g_api->flush();
}

static uint8_t pat_pixel(uint8_t pat, int16_t x, int16_t y) {
    uint8_t row = s_pat8x8[pat & 15][y & 7];
    return (uint8_t)((row & (0x80 >> (x & 7))) ? 0 : 1);
}

static void fill_rect_gpat(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t pat, uint8_t clip_cv) {
    uint8_t __far *fb = g_api->fb_ptr();
    int16_t px, py;
    int16_t x1 = x + w, y1 = y + h;
    if (clip_cv) {
        if (x < CV_X) x = CV_X;
        if (y < CV_Y) y = CV_Y;
        if (x1 > CV_X + CV_W) x1 = CV_X + CV_W;
        if (y1 > CV_Y + CV_H) y1 = CV_Y + CV_H;
    } else {
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x1 > GEOS_W) x1 = GEOS_W;
        if (y1 > GEOS_H) y1 = GEOS_H;
    }
    if (x >= x1 || y >= y1) return;
    for (py = y; py < y1; py++) {
        uint8_t prow = s_pat8x8[pat & 15][py & 7];
        uint16_t row_off = (uint16_t)((py << 6) + (py << 4));
        for (px = x; px < x1; px++) {
            uint8_t bit = (uint8_t)(0x80 >> (px & 7));
            if (prow & bit) fb[row_off + (px >> 3)] &= (uint8_t)~bit;
            else            fb[row_off + (px >> 3)] |= bit;
        }
    }
    g_api->dirty_add(x, y, x1 - x, y1 - y);
}

static void cv_putpixel(int16_t x, int16_t y, uint8_t val) {
    if (x < CV_X || x >= CV_X + CV_W || y < CV_Y || y >= CV_Y + CV_H) return;
    g_api->putpixel(x, y, val);
}

static void cv_brush_dab(int16_t x, int16_t y, uint8_t mode, uint8_t pen_ink) {
    int16_t dx, dy;
    if (mode == 2) {
        /* Eraser: 7x5 white block */
        for (dy = -2; dy <= 2; dy++)
            for (dx = -3; dx <= 3; dx++)
                cv_putpixel(x + dx, y + dy, 1);
    } else if (mode == 1) {
        /* 1px Pencil */
        cv_putpixel(x, y, pen_ink);
    } else {
        /* Paintbrush: 5 selectable shapes using active 8x8 pattern */
        switch (s_brush) {
        case 0:
            cv_putpixel(x, y, pat_pixel(s_pat, x, y));
            break;
        case 1:
            for (dy = -1; dy <= 1; dy++)
                for (dx = -1; dx <= 1; dx++)
                    cv_putpixel(x + dx, y + dy, pat_pixel(s_pat, x + dx, y + dy));
            break;
        case 2:
            for (dy = -2; dy <= 2; dy++) {
                int16_t rx = (dy == -2 || dy == 2) ? 1 : 2;
                for (dx = -rx; dx <= rx; dx++)
                    cv_putpixel(x + dx, y + dy, pat_pixel(s_pat, x + dx, y + dy));
            }
            break;
        case 3:
            for (dy = -1; dy <= 1; dy++)
                for (dx = -3; dx <= 3; dx++)
                    cv_putpixel(x + dx, y + dy, pat_pixel(s_pat, x + dx, y + dy));
            break;
        default:
            for (dy = -3; dy <= 3; dy++)
                for (dx = -1; dx <= 1; dx++)
                    cv_putpixel(x + dx, y + dy, pat_pixel(s_pat, x + dx, y + dy));
            break;
        }
    }
}

static void cv_draw_line_brush(int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                               uint8_t mode, uint8_t pen_ink) {
    int16_t dx = x1 - x0, dy = y1 - y0;
    int16_t sx = (dx >= 0) ? 1 : -1, sy = (dy >= 0) ? 1 : -1, err;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    err = dx - dy;
    while (1) {
        cv_brush_dab(x0, y0, mode, pen_ink);
        if (x0 == x1 && y0 == y1) break;
        {
            int16_t e2 = err << 1;
            if (e2 > -dy) { err -= dy; x0 += sx; }
            if (e2 < dx)  { err += dx; y0 += sy; }
        }
    }
}

static uint16_t lfsr_next(void) {
    uint16_t b = (uint16_t)((s_rng & 1) ? 0xB400 : 0);
    s_rng = (uint16_t)((s_rng >> 1) ^ b);
    return s_rng;
}

static void cv_spray_dab(int16_t cx, int16_t cy) {
    uint8_t i;
    for (i = 0; i < 10; i++) {
        uint16_t r = lfsr_next();
        int16_t dx = (int16_t)((r & 15) - 7);
        int16_t dy = (int16_t)(((r >> 4) & 7) - 3);
        if (dx * dx + (dy * dy << 2) <= 56) {
            cv_putpixel(cx + dx, cy + dy, pat_pixel(s_pat, cx + dx, cy + dy));
        }
    }
}

/* Pure 16-bit polygon-approximated ellipse (empty or pattern-filled) */
static void cv_draw_ellipse(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t filled) {
    int16_t lx = (x0 < x1) ? x0 : x1, rx = (x0 < x1) ? x1 : x0;
    int16_t ty = (y0 < y1) ? y0 : y1, by = (y0 < y1) ? y1 : y0;
    int16_t cx = (lx + rx) >> 1, cy = (ty + by) >> 1;
    int16_t a = (rx - lx) >> 1, b = (by - ty) >> 1;
    int16_t px[17], py[17];
    uint8_t i;

    if (a < 1 && b < 1) { cv_putpixel(cx, cy, 0); return; }

    for (i = 0; i <= 16; i++) {
        px[i] = (int16_t)((a * (int16_t)s_qcos[i]) >> 8);
        py[i] = (int16_t)((b * (int16_t)s_qcos[16 - i]) >> 8);
    }

    if (filled && b > 0 && a > 0) {
        uint8_t __far *fb = g_api->fb_ptr();
        int16_t dy;
        for (dy = -b; dy <= b; dy++) {
            int16_t ady = (dy < 0) ? -dy : dy;
            int16_t span = 0;
            int16_t py_cur = cy + dy;
            if (py_cur < CV_Y || py_cur >= CV_Y + CV_H) continue;
            for (i = 0; i < 16; i++) {
                if (ady >= py[i] && ady <= py[i + 1]) {
                    int16_t dpy = py[i + 1] - py[i];
                    if (dpy <= 0) span = px[i];
                    else span = px[i] + (int16_t)(((px[i + 1] - px[i]) * (ady - py[i])) / dpy);
                    break;
                }
            }
            if (span > 0) {
                int16_t x;
                int16_t sx = cx - span, ex = cx + span;
                if (sx < CV_X) sx = CV_X;
                if (ex >= CV_X + CV_W) ex = CV_X + CV_W - 1;
                for (x = sx; x <= ex; x++) {
                    fb_setpx(fb, x, py_cur, pat_pixel(s_pat, x, py_cur));
                }
            }
        }
        g_api->dirty_add(lx, ty, rx - lx + 1, by - ty + 1);
    }

    /* Crisp 1px black outline across all 4 quadrants */
    for (i = 0; i < 16; i++) {
        g_api->line(cx + px[i], cy - py[i], cx + px[i + 1], cy - py[i + 1], 0);
        g_api->line(cx - px[i], cy - py[i], cx - px[i + 1], cy - py[i + 1], 0);
        g_api->line(cx + px[i], cy + py[i], cx + px[i + 1], cy + py[i + 1], 0);
        g_api->line(cx - px[i], cy + py[i], cx - px[i + 1], cy + py[i + 1], 0);
    }
}

/* Draw dashed marquee box */
static void cv_draw_dashed_rect(int16_t x, int16_t y, int16_t w, int16_t h) {
    int16_t i;
    for (i = 0; i < w; i++) {
        if ((i & 3) < 2) {
            cv_putpixel(x + i, y, 0);
            cv_putpixel(x + i, y + h - 1, 0);
        }
    }
    for (i = 0; i < h; i++) {
        if ((i & 3) < 2) {
            cv_putpixel(x, y + i, 0);
            cv_putpixel(x + w - 1, y + i, 0);
        }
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
    if (s_pat == 0 && target == 0) return;
    if (s_pat == 1 && target == 1) return;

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

    /* Pass 2: apply 8x8 pattern to every pixel flipped vs undo snapshot */
    if (s_pat > 1) {
        int16_t x, y;
        for (y = min_y; y <= max_y; y++) {
            uint16_t urow = (uint16_t)((uint16_t)(y - CV_Y) * CV_STRIDE);
            for (x = min_x; x <= max_x; x++) {
                uint16_t cx = (uint16_t)(x - CV_X);
                uint8_t old_v = (s_undo_buf[urow + (cx >> 3)] & (0x80 >> (cx & 7))) ? 1 : 0;
                if (g_api->getpixel(x, y) != old_v) {
                    g_api->putpixel(x, y, pat_pixel(s_pat, x, y));
                }
            }
        }
    }
    g_api->flush();
}

/* =========================================================================
 * VLIR 4-Strip Save/Load + Auto-Generated 24x21 Thumbnail Icon
 * ========================================================================= */
static void build_thumbnail_icon(uint8_t *out_icon) {
    uint16_t r, c;
    s_zero(out_icon, GEOS_ICON_BYTES);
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
    if (g_api->vlir_create(path, VLIR_TYPE_PAINT, "geoPaint", "geoPaint 568x144 4-Strip", icon) != 0) {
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
        int rd = g_api->vlir_read_record(path, strip, (void __far *)s_strip_buf, sizeof(s_strip_buf));
        if (rd >= (int)CV_STRIP_B) {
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
 * Authentic C64 GEOS geoPaint Chrome Renderer
 * ========================================================================= */
static const char *doc_title_short(void) {
    const char *p = s_file_path, *last = s_file_path;
    if (!s_file_path[0]) return "My Picture";
    while (*p) {
        if (*p == '/' || *p == ':') last = p + 1;
        p++;
    }
    return last[0] ? last : "My Picture";
}

static void draw_top_bar_chrome(void) {
    int16_t menu_end;
    uint8_t i;
    int16_t y;

    g_api->menu_draw_bar(s_menus, MENU_COUNT, -1);

    /* Dashed vertical dividers between menu items + crisp right edge */
    for (i = 1; i < MENU_COUNT; i++) {
        int16_t dx = s_menus[i].x - 1;
        for (y = 2; y < GEOS_MENU_BAR_H - 2; y += 2) {
            g_api->putpixel(dx, y, 0);
        }
    }
    menu_end = s_menus[MENU_COUNT - 1].x + s_menus[MENU_COUNT - 1].w + 2;
    g_api->vline(menu_end, 0, GEOS_MENU_BAR_H, 0);

    /* Fill desktop gap between menu bar and [Tasks:N] badge with 50% gray */
    if (menu_end + 1 < 570) {
        g_api->rect_fill(menu_end + 1, 0, 570 - (menu_end + 1), GEOS_MENU_BAR_H, PAT_GRAY50);
    }

    /* Classic GEOS horizontal-striped document title tab above canvas */
    {
        int16_t tx = 304, tw = 254, ty = 1, th = 13;
        const char *title = doc_title_short();
        int16_t lw = g_api->text_width(title);
        int16_t lx = tx + ((tw - lw) >> 1);

        g_api->rect_fill(tx + 2, ty + 1, tw - 4, th - 1, PAT_WHITE);
        /* Chamfered top corners & outer frame */
        g_api->hline(tx + 3, ty, tw - 6, 0);
        g_api->putpixel(tx + 2, ty + 1, 0); g_api->putpixel(tx + 1, ty + 2, 0);
        g_api->putpixel(tx + tw - 3, ty + 1, 0); g_api->putpixel(tx + tw - 2, ty + 2, 0);
        g_api->vline(tx, ty + 3, th - 3, 0);
        g_api->vline(tx + tw - 1, ty + 3, th - 3, 0);

        /* Horizontal GEOS stripes */
        for (y = ty + 2; y < ty + th; y += 2) {
            int16_t inset = (y == ty + 2) ? 2 : 1;
            g_api->hline(tx + inset, y, tw - (inset << 1), 0);
        }
        /* White pill behind centered document title */
        g_api->rect_fill(lx - 8, ty + 2, lw + 16, th - 3, PAT_WHITE);
        g_api->draw_text_clip(lx, ty + 3, tw - 20, title, 0);
    }
}

static void draw_toolbox(void) {
    int i;
    const char *btn_lbl;

    /* Gray desktop around left toolbox & beveled pattern box */
    g_api->rect_fill(0, GEOS_MENU_BAR_H, CV_X - 1, GEOS_H - GEOS_MENU_BAR_H, PAT_GRAY50);

    /* Outer framed toolbox container */
    g_api->rect_fill(TB_X, TB_Y, TB_W, TB_H, PAT_WHITE);
    g_api->rect_frame(TB_X, TB_Y, TB_W, TB_H, 0);
    g_api->vline(TB_X + 1 + TB_CELL_W, TB_Y, TB_PAT_Y - TB_Y, 0);

    /* 2x7 Pixel-Art Tool Grid */
    for (i = 0; i < TOOL_COUNT; i++) {
        int16_t col = i & 1;
        int16_t row = i >> 1;
        int16_t tx = TB_X + 1 + col * (TB_CELL_W + 1);
        int16_t ty = TB_Y + 1 + row * (TB_CELL_H + 1);
        uint8_t sel = (uint8_t)(i == s_tool);

        g_api->rect_fill(tx, ty, TB_CELL_W, TB_CELL_H, sel ? PAT_BLACK : PAT_WHITE);
        g_api->blit_bitmap(tx + 3, ty + 2, 20, 12,
                           (const uint8_t __far *)s_tool_icons[i],
                           sel ? BLIT_INV : BLIT_COPY);
        if (sel) {
            /* Crisp inner white highlight frame like C64 geoPaint */
            g_api->rect_frame(tx + 1, ty + 1, TB_CELL_W - 2, TB_CELL_H - 2, 1);
        }
        g_api->hline(TB_X, ty + TB_CELL_H, TB_W, 0);
    }

    /* Full-width "pattern" / "styles" toggle button */
    btn_lbl = (s_tool == TOOL_TEXT && !s_force_pat_tray) ? "pattern" : "pattern";
    if (s_tool == TOOL_TEXT && s_force_pat_tray) btn_lbl = "styles";
    {
        int16_t lw = g_api->text_width(btn_lbl);
        g_api->draw_text(TB_X + ((TB_W - lw) >> 1), TB_PAT_Y + 3, btn_lbl, 0);
    }
    g_api->hline(TB_X, TB_UNDO_Y - 1, TB_W, 0);

    /* Full-width "Undo" button */
    {
        int16_t lw = g_api->text_width("Undo");
        g_api->draw_text(TB_X + ((TB_W - lw) >> 1), TB_UNDO_Y + 3, "Undo", 0);
    }

    /* Bottom-Left Beveled Active Pattern Preview Box (classic MacPaint/geoPaint!) */
    g_api->rect_fill(PV_X, PV_Y, PV_W, PV_H, PAT_WHITE);
    g_api->rect_frame(PV_X, PV_Y, PV_W, PV_H, 0);
    g_api->line(PV_X + 1, PV_Y + 1, PV_X + 9, PV_Y + 6, 0);
    g_api->line(PV_X + PV_W - 2, PV_Y + 1, PV_X + PV_W - 10, PV_Y + 6, 0);
    g_api->line(PV_X + 1, PV_Y + PV_H - 2, PV_X + 9, PV_Y + PV_H - 7, 0);
    g_api->line(PV_X + PV_W - 2, PV_Y + PV_H - 2, PV_X + PV_W - 10, PV_Y + PV_H - 7, 0);
    fill_rect_gpat(PV_X + 10, PV_Y + 7, PV_W - 20, PV_H - 14, s_pat, 0);
    g_api->rect_frame(PV_X + 9, PV_Y + 6, PV_W - 18, PV_H - 12, 0);
}

static void draw_checkbox(int16_t x, int16_t y, uint8_t checked, const char *label, uint8_t style) {
    g_api->rect_fill(x, y, 11, 10, checked ? PAT_BLACK : PAT_WHITE);
    g_api->rect_frame(x, y, 11, 10, 0);
    draw_styled_text(x + 16, y + 1, label, FONT_BSW, style, 0);
}

static void draw_bottom_tray(void) {
    int i;

    /* Gray desktop around bottom tray */
    g_api->rect_fill(CV_X - 1, CV_Y + CV_H + 1, GEOS_W - (CV_X - 1),
                     GEOS_H - (CV_Y + CV_H + 1), PAT_GRAY50);

    /* Framed floating GEOS tray */
    g_api->rect_fill(TRAY_X, TRAY_Y, TRAY_W, TRAY_H, PAT_WHITE);
    g_api->rect_frame(TRAY_X, TRAY_Y, TRAY_W, TRAY_H, 0);

    if (s_tool == TOOL_TEXT && !s_force_pat_tray) {
        /* Context Mode B: Text Font & 6 Style Checkboxes (like C64 geoPaint!) */
        char flbl[24];
        s_cpy(flbl, "Font: ");
        s_cat(flbl, s_fnt_names[s_font]);
        g_api->draw_button(TRAY_X + 8, TRAY_Y + 6, 116, 18, flbl, 0);
        g_api->vline(TRAY_X + 132, TRAY_Y + 3, TRAY_H - 6, 0);

        draw_checkbox(TRAY_X + 144, TRAY_Y + 4,  (uint8_t)(s_style == 0),         "plain text", 0);
        draw_checkbox(TRAY_X + 144, TRAY_Y + 17, (uint8_t)((s_style & TXT_BOLD) != 0),    "bold",      TXT_BOLD);
        draw_checkbox(TRAY_X + 292, TRAY_Y + 4,  (uint8_t)((s_style & TXT_ITALIC) != 0),  "italics",   TXT_ITALIC);
        draw_checkbox(TRAY_X + 292, TRAY_Y + 17, (uint8_t)((s_style & TXT_UNDER) != 0),   "underline", TXT_UNDER);
        draw_checkbox(TRAY_X + 440, TRAY_Y + 4,  (uint8_t)((s_style & TXT_OUTLINE) != 0), "outline",   TXT_OUTLINE);
        draw_checkbox(TRAY_X + 440, TRAY_Y + 17, (uint8_t)((s_style & TXT_REVERSE) != 0), "reverse",   TXT_REVERSE);
    } else {
        /* Context Mode A: 16 GEOS Fill Patterns + 5 Brush Shapes */
        for (i = 0; i < GPAT_COUNT; i++) {
            int16_t px = TRAY_X + 8 + i * 26;
            int16_t py = TRAY_Y + 7;
            fill_rect_gpat(px, py, 24, 18, (uint8_t)i, 0);
            g_api->rect_frame(px, py, 24, 18, 0);
            if ((uint8_t)i == s_pat) {
                /* Active pointer arrow above swatch + double frame */
                g_api->hline(px + 8, py - 4, 8, 0);
                g_api->hline(px + 10, py - 3, 4, 0);
                g_api->putpixel(px + 11, py - 2, 0);
                g_api->putpixel(px + 12, py - 2, 0);
                g_api->rect_frame(px - 1, py - 1, 26, 20, 0);
            }
        }

        /* Divider + 5 Brush Shape Buttons */
        g_api->vline(TRAY_X + 428, TRAY_Y + 3, TRAY_H - 6, 0);
        for (i = 0; i < 5; i++) {
            int16_t bx = TRAY_X + 436 + i * 26;
            int16_t by = TRAY_Y + 6;
            int16_t cx = bx + 11, cy = by + 9;
            uint8_t sel = (uint8_t)(i == s_brush);
            g_api->rect_fill(bx, by, 22, 19, sel ? PAT_BLACK : PAT_WHITE);
            g_api->rect_frame(bx, by, 22, 19, 0);
            {
                uint8_t ink = sel ? 1 : 0;
                if (i == 0) {
                    g_api->putpixel(cx, cy, ink);
                    g_api->putpixel(cx + 1, cy, ink);
                } else if (i == 1) {
                    g_api->rect_fill(cx - 1, cy - 1, 3, 3, sel ? PAT_WHITE : PAT_BLACK);
                } else if (i == 2) {
                    g_api->rect_fill(cx - 2, cy - 1, 5, 3, sel ? PAT_WHITE : PAT_BLACK);
                    g_api->hline(cx - 1, cy - 2, 3, ink);
                    g_api->hline(cx - 1, cy + 2, 3, ink);
                } else if (i == 3) {
                    g_api->rect_fill(cx - 4, cy - 1, 9, 3, sel ? PAT_WHITE : PAT_BLACK);
                } else {
                    g_api->rect_fill(cx - 1, cy - 4, 3, 9, sel ? PAT_WHITE : PAT_BLACK);
                }
            }
        }
    }
}

static void draw_chrome(uint8_t clear_canvas) {
    draw_top_bar_chrome();
    draw_toolbox();

    /* Canvas border & right/top gray margins */
    g_api->rect_fill(CV_X - 1, GEOS_MENU_BAR_H, GEOS_W - (CV_X - 1), CV_Y - GEOS_MENU_BAR_H, PAT_GRAY50);
    g_api->rect_fill(CV_X + CV_W, CV_Y - 1, GEOS_W - (CV_X + CV_W), CV_H + 2, PAT_GRAY50);
    g_api->rect_frame(CV_X - 1, CV_Y - 1, CV_W + 2, CV_H + 2, 0);
    if (clear_canvas) {
        g_api->rect_fill(CV_X, CV_Y, CV_W, CV_H, PAT_WHITE);
    }

    draw_bottom_tray();
    g_api->flush();
}

static int dispatch_cmd(uint16_t cmd) {
    switch (cmd) {
    case CMD_ABOUT:
        g_api->dlg_alert("About geoPaint",
                         "hobbyOS GEOS 1-Bit Paint Studio (INT 0x60)",
                         "14 Tools | 16 Patterns | 4 Fonts | 4-Strip VLIR");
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
            if (s_file_path[0]) s_ncpy(p, s_file_path, sizeof(p));
            else geos_path("ART.VLR", p, sizeof(p));
            if (g_api->dlg_input("Open Painting", "VLIR (.VLR) path:", p, sizeof(p)) && p[0]) {
                s_ncpy(s_file_path, p, sizeof(s_file_path));
                load_vlir_painting(s_file_path);
                draw_chrome(0);
            }
        }
        break;
    case CMD_FILE_SAVE:
        if (!s_file_path[0]) {
            geos_path("ART.VLR", s_file_path, sizeof(s_file_path));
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
            if (s_file_path[0]) s_ncpy(p, s_file_path, sizeof(p));
            else geos_path("ART.VLR", p, sizeof(p));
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
    case CMD_BRUSH_0:     s_brush = 0; draw_bottom_tray(); g_api->flush(); break;
    case CMD_BRUSH_1:     s_brush = 1; draw_bottom_tray(); g_api->flush(); break;
    case CMD_BRUSH_2:     s_brush = 2; draw_bottom_tray(); g_api->flush(); break;
    case CMD_BRUSH_3:     s_brush = 3; draw_bottom_tray(); g_api->flush(); break;
    case CMD_BRUSH_4:     s_brush = 4; draw_bottom_tray(); g_api->flush(); break;
    case CMD_FONT_BSW:    s_font = FONT_BSW;   s_tool = TOOL_TEXT; s_force_pat_tray = 0; draw_chrome(0); break;
    case CMD_FONT_ROMA:   s_font = FONT_ROMA;  s_tool = TOOL_TEXT; s_force_pat_tray = 0; draw_chrome(0); break;
    case CMD_FONT_MONO:   s_font = FONT_MONO;  s_tool = TOOL_TEXT; s_force_pat_tray = 0; draw_chrome(0); break;
    case CMD_FONT_TITLE:  s_font = FONT_TITLE; s_tool = TOOL_TEXT; s_force_pat_tray = 0; draw_chrome(0); break;
    }
    return 0;
}

void app_main(void) {
    const char *args = os_get_args();
#ifdef GEOS_SELF_TEST
    uint8_t self_test = 0;
#endif

    g_api = geos_api_connect();
    if (!g_api) {
        os_puts("GEOPAINT.GEO requires hobbyOS GEOS (run 'geos').\n");
        os_exit(1);
    }

    s_file_path[0] = '\0';
    load_all_fonts();

#ifdef GEOS_SELF_TEST
    if (args && args[0] == '/' && (args[1] == 't' || args[1] == 'T')) {
        self_test = 1;
    } else
#endif
    if (args && args[0]) {
        s_ncpy(s_file_path, args, sizeof(s_file_path));
    }

    g_api->menu_layout(s_menus, MENU_COUNT);
    draw_chrome(1);
    if (s_file_path[0]) load_vlir_painting(s_file_path);
    canvas_save_undo();
    g_api->cursor_show();

#ifdef GEOS_SELF_TEST
    if (self_test) {
        char tp[80];
        uint16_t pw = 0, ph = 0;
        geos_path("PTEST.VLR", tp, sizeof(tp));
        fill_rect_gpat(CV_X + 20, CV_Y + 20, 40, 20, 2, 1);
        cv_draw_ellipse(CV_X + 100, CV_Y + 40, CV_X + 150, CV_Y + 90, 1);
        draw_styled_text(CV_X + 180, CV_Y + 50, "GEOPAINT", FONT_BSW, TXT_BOLD | TXT_OUTLINE, 1);
        g_api->flush();
        if (save_vlir_painting(tp) != 0) { g_api->app_exit(1); }
        g_api->rect_fill(CV_X, CV_Y, CV_W, CV_H, PAT_WHITE);
        load_vlir_painting(tp);
        os_file_delete(tp);
        s_has_sel = 1; s_sel_x = CV_X + 20; s_sel_y = CV_Y + 20; s_sel_w = 32; s_sel_h = 16;
        copy_sel_to_photo_scrap(0);
        if (g_api->scrap_read_photo(&pw, &ph, (uint8_t __far *)s_strip_buf, sizeof(s_strip_buf)) <= 0 ||
            pw != 32 || ph != 16) {
            g_api->app_exit(1);
        }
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
            draw_top_bar_chrome();
            g_api->flush();
            if (cmd && dispatch_cmd(cmd)) break;
        } else if (key == KEY_CTRL_C) { copy_sel_to_photo_scrap(0); }
        else if (key == KEY_CTRL_X)   { copy_sel_to_photo_scrap(1); }
        else if (key == KEY_CTRL_V)   { paste_photo_scrap_at(CV_X + 16, CV_Y + 16); }
        else if (key == 'u' || key == 'U') { canvas_restore_undo(); }

        if (click) {
            /* 1. Top Menu Bar */
            if (my < GEOS_MENU_BAR_H) {
                uint8_t i;
                for (i = 0; i < MENU_COUNT; i++) {
                    if (mx >= s_menus[i].x && mx < s_menus[i].x + s_menus[i].w) {
                        uint16_t cmd = g_api->menu_track(s_menus, MENU_COUNT, (int8_t)i);
                        draw_top_bar_chrome();
                        g_api->flush();
                        if (cmd && dispatch_cmd(cmd)) goto quit_paint;
                        break;
                    }
                }
                continue;
            }

            /* 2. Left Toolbox (2x7 Icons + Pattern/Styles + Undo) */
            if (pt_in(mx, my, TB_X, TB_Y, TB_W, TB_H)) {
                if (my >= TB_UNDO_Y) {
                    /* Flash Undo button & restore */
                    g_api->rect_invert(TB_X + 1, TB_UNDO_Y, TB_W - 2, 14);
                    g_api->flush();
                    canvas_restore_undo();
                    g_api->rect_invert(TB_X + 1, TB_UNDO_Y, TB_W - 2, 14);
                    g_api->flush();
                } else if (my >= TB_PAT_Y) {
                    if (s_tool == TOOL_TEXT) {
                        s_force_pat_tray ^= 1;
                    } else {
                        s_pat = (uint8_t)((s_pat + 1) & 15);
                    }
                    draw_toolbox();
                    draw_bottom_tray();
                    g_api->flush();
                } else {
                    int i;
                    for (i = 0; i < TOOL_COUNT; i++) {
                        int16_t tx = TB_X + 1 + (i & 1) * (TB_CELL_W + 1);
                        int16_t ty = TB_Y + 1 + (i >> 1) * (TB_CELL_H + 1);
                        if (pt_in(mx, my, tx, ty, TB_CELL_W, TB_CELL_H)) {
                            s_tool = (uint8_t)i;
                            s_force_pat_tray = 0;
                            draw_toolbox();
                            draw_bottom_tray();
                            g_api->flush();
                            break;
                        }
                    }
                }
                continue;
            }

            /* 3. Bottom-Left Beveled Active Pattern Preview (click to cycle pattern) */
            if (pt_in(mx, my, PV_X, PV_Y, PV_W, PV_H)) {
                s_pat = (uint8_t)((s_pat + 1) & 15);
                draw_toolbox();
                draw_bottom_tray();
                g_api->flush();
                continue;
            }

            /* 4. Bottom Floating Context Tray */
            if (pt_in(mx, my, TRAY_X, TRAY_Y, TRAY_W, TRAY_H)) {
                if (s_tool == TOOL_TEXT && !s_force_pat_tray) {
                    if (pt_in(mx, my, TRAY_X + 8, TRAY_Y + 6, 116, 18)) {
                        s_font = (uint8_t)((s_font + 1) & 3);
                    } else if (pt_in(mx, my, TRAY_X + 140, TRAY_Y + 2, 140, 13)) {
                        s_style = 0;
                    } else if (pt_in(mx, my, TRAY_X + 140, TRAY_Y + 15, 140, 14)) {
                        s_style ^= TXT_BOLD;
                    } else if (pt_in(mx, my, TRAY_X + 288, TRAY_Y + 2, 140, 13)) {
                        s_style ^= TXT_ITALIC;
                    } else if (pt_in(mx, my, TRAY_X + 288, TRAY_Y + 15, 140, 14)) {
                        s_style ^= TXT_UNDER;
                    } else if (pt_in(mx, my, TRAY_X + 436, TRAY_Y + 2, 130, 13)) {
                        s_style ^= TXT_OUTLINE;
                    } else if (pt_in(mx, my, TRAY_X + 436, TRAY_Y + 15, 130, 14)) {
                        s_style ^= TXT_REVERSE;
                    }
                    draw_bottom_tray();
                    g_api->flush();
                } else {
                    int i;
                    for (i = 0; i < GPAT_COUNT; i++) {
                        if (pt_in(mx, my, TRAY_X + 8 + i * 26, TRAY_Y + 4, 25, 23)) {
                            s_pat = (uint8_t)i;
                            draw_toolbox();
                            draw_bottom_tray();
                            g_api->flush();
                            break;
                        }
                    }
                    for (i = 0; i < 5; i++) {
                        if (pt_in(mx, my, TRAY_X + 436 + i * 26, TRAY_Y + 5, 23, 21)) {
                            s_brush = (uint8_t)i;
                            draw_bottom_tray();
                            g_api->flush();
                            break;
                        }
                    }
                }
                continue;
            }

            /* 5. Canvas Drawing */
            if (pt_in(mx, my, CV_X, CV_Y, CV_W, CV_H)) {
                if (s_tool == TOOL_PEN || s_tool == TOOL_BRUSH || s_tool == TOOL_ERASE) {
                    int16_t lx = mx, ly = my;
                    uint8_t mode = (s_tool == TOOL_ERASE) ? 2 : ((s_tool == TOOL_PEN) ? 1 : 0);
                    /* Authentic MacPaint/geoPaint pencil toggles black/white based on start pixel */
                    uint8_t pen_ink = (uint8_t)((g_api->getpixel(mx, my) == 0) ? 1 : 0);
                    canvas_save_undo();
                    cv_brush_dab(mx, my, mode, pen_ink);
                    g_api->flush();
                    while (btns & 1) {
                        g_api->input_poll(0, 0, 0, &mx, &my, &btns);
                        if (mx != lx || my != ly) {
                            cv_draw_line_brush(lx, ly, mx, my, mode, pen_ink);
                            g_api->flush();
                            lx = mx; ly = my;
                        }
                    }
                } else if (s_tool == TOOL_SPRAY) {
                    canvas_save_undo();
                    cv_spray_dab(mx, my);
                    g_api->flush();
                    while (btns & 1) {
                        g_api->input_poll(0, 0, 0, &mx, &my, &btns);
                        if (pt_in(mx, my, CV_X, CV_Y, CV_W, CV_H)) {
                            cv_spray_dab(mx, my);
                            g_api->flush();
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
                        draw_styled_text(mx, my, tbuf, s_font, s_style, 1);
                        g_api->flush();
                    }
                } else if (s_tool == TOOL_MOVE) {
                    paste_photo_scrap_at(mx, my);
                } else if (s_tool == TOOL_LINE || s_tool == TOOL_RULER ||
                           s_tool == TOOL_BOX  || s_tool == TOOL_FBOX ||
                           s_tool == TOOL_CIRCLE || s_tool == TOOL_FCIRCLE ||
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

                        /* Constrain Ruler tool to horizontal, vertical, or 45-deg axis */
                        if (s_tool == TOOL_RULER) {
                            int16_t adx = mx - x0, ady = my - y0;
                            int16_t sx = (adx >= 0) ? 1 : -1, sy = (ady >= 0) ? 1 : -1;
                            if (adx < 0) adx = -adx;
                            if (ady < 0) ady = -ady;
                            if (adx > (ady << 1)) {
                                my = y0;
                            } else if (ady > (adx << 1)) {
                                mx = x0;
                            } else {
                                int16_t d = (adx < ady) ? adx : ady;
                                mx = x0 + sx * d;
                                my = y0 + sy * d;
                            }
                        }

                        if (mx != ex || my != ey) {
                            int16_t rx, ry, rw, rh;
                            g_api->recover_rect(old_x, old_y, old_w, old_h);
                            ex = mx; ey = my;

                            rx = (x0 < ex) ? x0 : ex;
                            ry = (y0 < ey) ? y0 : ey;
                            rw = ((x0 < ex) ? (ex - x0) : (x0 - ex)) + 1;
                            rh = ((y0 < ey) ? (ey - y0) : (y0 - ey)) + 1;

                            if (s_tool == TOOL_LINE || s_tool == TOOL_RULER) {
                                g_api->line(x0, y0, ex, ey, 0);
                            } else if (s_tool == TOOL_SELECT) {
                                cv_draw_dashed_rect(rx, ry, rw, rh);
                            } else if (s_tool == TOOL_BOX) {
                                g_api->rect_frame(rx, ry, rw, rh, 0);
                            } else if (s_tool == TOOL_FBOX) {
                                fill_rect_gpat(rx, ry, rw, rh, s_pat, 1);
                                g_api->rect_frame(rx, ry, rw, rh, 0);
                            } else if (s_tool == TOOL_CIRCLE) {
                                cv_draw_ellipse(x0, y0, ex, ey, 0);
                            } else if (s_tool == TOOL_FCIRCLE) {
                                cv_draw_ellipse(x0, y0, ex, ey, 1);
                            }
                            old_x = rx - 1; old_y = ry - 1;
                            old_w = rw + 2; old_h = rh + 2;
                            g_api->flush();
                        }
                    }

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
    g_api->app_exit(0);
}
