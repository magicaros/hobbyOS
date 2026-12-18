/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS geoWrite (/GEOS/APPS/GEOWRITE.GEO)
 * Native multi-page GEOS Word Processor & Desktop Publisher running on
 * the resident INT 0x60 GEOS Kernal API.
 * Features:
 * - Loadable proportional/fixed fonts (/GEOS/FONTS/{BSW,ROMA,MONO,TITLE}.FNT)
 * - Per-character font & algorithmic styles (Plain, Bold, Italic, Underline)
 * - Left / Center alignment, text selection, Ctrl+A/C/X/V (TEXT.SCR)
 * - Inline PHOTO.SCR bitmap embedding per page (persisted in VLIR!)
 * - 16-page VLIR (.VLR, VLIR_TYPE_WRITE) documents + Plain .TXT Import/Export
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

/* =========================================================================
 * Loadable .FNT Font Subsystem (4 fonts cached in DGROUP)
 * ========================================================================= */
#define FONT_BSW    0
#define FONT_ROMA   1
#define FONT_MONO   2
#define FONT_TITLE  3
#define FONT_COUNT  4

#define STYLE_BOLD    0x04
#define STYLE_ITALIC  0x08
#define STYLE_UNDER   0x10
#define ALIGN_MASK    0x60
#define ALIGN_SHIFT   5
#define ALIGN_LEFT    0x00
#define ALIGN_CENTER  0x20
#define ALIGN_RIGHT   0x40
#define ALIGN_FULL    0x60
#define STYLE_OUTLINE 0x80

#define ATTR_FONT(a)  ((uint8_t)((a) & 0x03))
#define ATTR_ALIGN(a) ((uint8_t)((a) & ALIGN_MASK))

#pragma pack(push, 1)
typedef struct {
    char    magic[4];   /* "GFNT" */
    uint8_t height;     /* 8..16 */
    uint8_t row_bytes;  /* 1 or 2 */
    char    name[10];
    uint8_t widths[95];
} gfnt_hdr_t;
#pragma pack(pop)

/* Static storage for all 4 loaded fonts (~5.7 KB total) */
static uint8_t s_fnt_small[3][1024];  /* BSW, ROMA, MONO (966 B each) */
static uint8_t s_fnt_title[2848];     /* TITLE (2,771 B) */
static uint8_t s_fnt_loaded[FONT_COUNT];

static const char *s_fnt_paths[FONT_COUNT] = {
    "FONTS/BSW.FNT",
    "FONTS/ROMA.FNT",
    "FONTS/MONO.FNT",
    "FONTS/TITLE.FNT"
};

static const char *s_fnt_names[FONT_COUNT] = {
    "BSW", "Roma", "Mono", "Title"
};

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

static const gfnt_hdr_t *get_font_hdr(uint8_t fid) {
    if (fid >= FONT_COUNT) fid = FONT_BSW;
    if (!s_fnt_loaded[fid]) return 0;
    return (fid == FONT_TITLE) ? (const gfnt_hdr_t *)s_fnt_title
                               : (const gfnt_hdr_t *)s_fnt_small[fid];
}

static void load_all_fonts(void) {
    uint8_t i;
    char fp[80];
    for (i = 0; i < FONT_COUNT; i++) {
        uint8_t *dst = (i == FONT_TITLE) ? s_fnt_title : s_fnt_small[i];
        uint16_t cap = (i == FONT_TITLE) ? sizeof(s_fnt_title) : sizeof(s_fnt_small[0]);
        uint16_t rd;
        const gfnt_hdr_t *h;
        geos_path(s_fnt_paths[i], fp, sizeof(fp));
        rd = os_file_read(fp, (void __far *)dst, cap);
        h = (const gfnt_hdr_t *)dst;
        if (rd >= sizeof(gfnt_hdr_t) &&
            h->magic[0] == 'G' && h->magic[1] == 'F' &&
            h->magic[2] == 'N' && h->magic[3] == 'T') {
            s_fnt_loaded[i] = 1;
        } else {
            s_fnt_loaded[i] = 0;
        }
    }
}

static int16_t fnt_char_w(uint8_t attr, char c) {
    const gfnt_hdr_t *h = get_font_hdr(ATTR_FONT(attr));
    int16_t w;
    if (c < 32 || c > 126) c = '?';
    if (!h) w = g_api->char_width(c);
    else    w = (int16_t)h->widths[(uint8_t)(c - 32)];
    if (attr & STYLE_BOLD)    w += 1;
    if (attr & STYLE_OUTLINE) w += 2;
    return w;
}

static int16_t fnt_height(uint8_t attr) {
    const gfnt_hdr_t *h = get_font_hdr(ATTR_FONT(attr));
    return h ? (int16_t)h->height : GEOS_FONT_H;
}

static void fnt_draw_glyph(int16_t x, int16_t y, uint8_t attr, char c, uint8_t invert) {
    const gfnt_hdr_t *h = get_font_hdr(ATTR_FONT(attr));
    uint8_t idx;
    int16_t cw = fnt_char_w(attr, c);
    int16_t fh = fnt_height(attr);
    uint8_t __far *fb = g_api->fb_ptr();
    const uint8_t *gdata;
    int16_t r, col;

    if (c < 32 || c > 126) c = '?';
    if (invert) {
        g_api->rect_fill(x, y, cw, fh + 1, PAT_BLACK);
    }

    if (!h) {
        char tmp[2]; tmp[0] = c; tmp[1] = '\0';
        g_api->draw_text(x, y, tmp, invert);
        return;
    }

    idx = (uint8_t)(c - 32);
    gdata = ((const uint8_t *)h) + sizeof(gfnt_hdr_t) + (uint16_t)idx * (uint16_t)h->height * (uint16_t)h->row_bytes;

    for (r = 0; r < (int16_t)h->height; r++) {
        int16_t py = y + r;
        uint16_t row_bits;
        int16_t shear = ((attr & STYLE_ITALIC) && r < (fh >> 1)) ? 1 : 0;
        uint16_t row_off;

        if (py < 33 || py >= GEOS_H) continue;
        if (h->row_bytes == 1) {
            row_bits = (uint16_t)gdata[r] << 8;
        } else {
            row_bits = ((uint16_t)gdata[r * 2] << 8) | (uint16_t)gdata[r * 2 + 1];
        }
        if (attr & STYLE_BOLD) row_bits |= (row_bits >> 1);
        if (!row_bits) continue;

        row_off = (uint16_t)(((uint16_t)py << 6) + ((uint16_t)py << 4));
        for (col = 0; col < 16; col++) {
            if (row_bits & (0x8000U >> col)) {
                int16_t px = x + col + shear;
                if (attr & STYLE_OUTLINE) {
                    int16_t dx, dy;
                    for (dy = -1; dy <= 1; dy++) {
                        int16_t opy = py + dy;
                        if (opy < 0 || opy >= GEOS_H) continue;
                        {
                            uint16_t orow = (uint16_t)(((uint16_t)opy << 6) + ((uint16_t)opy << 4));
                            for (dx = -1; dx <= 1; dx++) {
                                int16_t opx = px + dx;
                                if ((dx == 0 && dy == 0) || opx < 0 || opx >= GEOS_W) continue;
                                {
                                    uint16_t off = (uint16_t)(orow + ((uint16_t)opx >> 3));
                                    uint8_t mask = (uint8_t)(0x80 >> (opx & 7));
                                    if (invert) fb[off] |= mask;
                                    else        fb[off] &= (uint8_t)~mask;
                                }
                            }
                        }
                    }
                } else if (px >= 0 && px < GEOS_W) {
                    uint16_t off = (uint16_t)(row_off + ((uint16_t)px >> 3));
                    uint8_t mask = (uint8_t)(0x80 >> (px & 7));
                    if (invert) fb[off] |= mask;
                    else        fb[off] &= (uint8_t)~mask;
                }
            }
        }
    }
    if (attr & STYLE_OUTLINE) {
        /* Hollow out glyph interior */
        for (r = 0; r < (int16_t)h->height; r++) {
            int16_t py = y + r;
            uint16_t row_bits;
            int16_t shear = ((attr & STYLE_ITALIC) && r < (fh >> 1)) ? 1 : 0;
            uint16_t row_off;
            if (py < 33 || py >= GEOS_H) continue;
            row_bits = (h->row_bytes == 1)
                ? ((uint16_t)gdata[r] << 8)
                : (((uint16_t)gdata[r * 2] << 8) | (uint16_t)gdata[r * 2 + 1]);
            if (!row_bits) continue;
            row_off = (uint16_t)(((uint16_t)py << 6) + ((uint16_t)py << 4));
            for (col = 0; col < 16; col++) {
                if (row_bits & (0x8000U >> col)) {
                    int16_t px = x + col + shear;
                    if (px >= 0 && px < GEOS_W) {
                        uint16_t off = (uint16_t)(row_off + ((uint16_t)px >> 3));
                        uint8_t mask = (uint8_t)(0x80 >> (px & 7));
                        if (invert) fb[off] &= (uint8_t)~mask;
                        else        fb[off] |= mask;
                    }
                }
            }
        }
    }

    if (attr & STYLE_UNDER) {
        g_api->hline(x, y + fh - 1, cw, invert ? 1 : 0);
    }
    g_api->dirty_add(x, y, cw + 1, fh + 1);
}

/* =========================================================================
 * Document & Page State (16 VLIR pages, parallel text + attr + inline photo)
 * ========================================================================= */
#define GW_MAX_CHARS    1024
#define GW_MAX_PAGES    16
#define GW_PHOTO_MAX    2600

#define PG_X            0
#define PG_Y            33
#define PG_W            640
#define PG_H            167
#define PG_DOG_SZ       18
#define TXT_X           10
#define TXT_Y           38
#define TXT_W           620
#define TXT_H           154
#define A4_LOGICAL_H    380
#define A4_MAX_SCROLL   (A4_LOGICAL_H - TXT_H)

static char     s_text[GW_MAX_CHARS];
static uint8_t  s_attr[GW_MAX_CHARS];
static uint16_t s_len_doc = 0;
static uint16_t s_cur = 0;
static uint16_t s_anchor = 0;
static uint8_t  s_cur_attr = FONT_BSW;
static uint8_t  s_line_space = 0; /* 0 = 1x, 1 = 1.5x, 2 = 2x */
static int16_t  s_scroll_y = 0;   /* A4 vertical scroll offset (0..A4_MAX_SCROLL) */
static uint8_t  s_page = 0;
static uint8_t  s_dirty = 0;
static char     s_doc_path[80];
static int16_t  s_pgbox_x = 290;

/* Inline PHOTO.SCR graphic embedded on current page */
static uint16_t s_photo_w = 0;
static uint16_t s_photo_h = 0;
static uint16_t s_photo_bytes = 0;
static uint8_t  s_photo_bits[GW_PHOTO_MAX];

/* Scratch buffer for VLIR page serialization */
static uint8_t  s_io_buf[GW_MAX_CHARS * 2 + 4];

/* Menus */
#define CMD_ABOUT       101
#define CMD_DA_NOTEPAD  102
#define CMD_DA_CALC     103
#define CMD_DA_SYSINFO  104
#define CMD_QUIT        105

#define CMD_FILE_NEW    201
#define CMD_FILE_OPEN   202
#define CMD_FILE_SAVE   203
#define CMD_FILE_SAVEAS 204
#define CMD_FILE_EXPTXT 205
#define CMD_FILE_IMPTXT 206

#define CMD_EDIT_CUT    301
#define CMD_EDIT_COPY   302
#define CMD_EDIT_PASTE  303
#define CMD_EDIT_PPHOTO 304
#define CMD_EDIT_CPHOTO 305
#define CMD_EDIT_SELALL 306

#define CMD_OPT_WCOUNT  451
#define CMD_OPT_SP1     452
#define CMD_OPT_SP15    453
#define CMD_OPT_SP2     454

#define CMD_PG_NEXT     461
#define CMD_PG_PREV     462
#define CMD_PG_GOTO     463
#define CMD_PG_CLEAR    464

#define CMD_FNT_BSW     401
#define CMD_FNT_ROMA    402
#define CMD_FNT_MONO    403
#define CMD_FNT_TITLE   404

#define CMD_STY_PLAIN   501
#define CMD_STY_BOLD    502
#define CMD_STY_ITALIC  503
#define CMD_STY_UNDER   504
#define CMD_STY_OUTLINE 505
#define CMD_ALN_LEFT    506
#define CMD_ALN_CENTER  507
#define CMD_ALN_RIGHT   508
#define CMD_ALN_FULL    509

static const geos_fmenu_item_t s_m_app[] = {
    { "About geoWrite", CMD_ABOUT,      1 },
    { 0,                0,              0 },
    { "Quit to deskTop",CMD_QUIT,       1 }
};

static const geos_fmenu_item_t s_m_file[] = {
    { "New Document",   CMD_FILE_NEW,    1 },
    { "Open .VLR...",   CMD_FILE_OPEN,   1 },
    { "Save",           CMD_FILE_SAVE,   1 },
    { "Save As...",     CMD_FILE_SAVEAS, 1 },
    { 0,                0,               0 },
    { "Import .TXT...", CMD_FILE_IMPTXT, 1 },
    { "Export .TXT...", CMD_FILE_EXPTXT, 1 }
};

static const geos_fmenu_item_t s_m_edit[] = {
    { "Cut  (Ctrl+X)",   CMD_EDIT_CUT,    1 },
    { "Copy (Ctrl+C)",   CMD_EDIT_COPY,   1 },
    { "Paste (Ctrl+V)",  CMD_EDIT_PASTE,  1 },
    { "Select All",      CMD_EDIT_SELALL, 1 },
    { 0,                 0,               0 },
    { "Paste PHOTO.SCR", CMD_EDIT_PPHOTO, 1 },
    { "Clear Photo",     CMD_EDIT_CPHOTO, 1 }
};

static const geos_fmenu_item_t s_m_opt[] = {
    { "Word Count...",     CMD_OPT_WCOUNT, 1 },
    { 0,                   0,              0 },
    { "Line Spacing: 1",   CMD_OPT_SP1,    1 },
    { "Line Spacing: 1.5", CMD_OPT_SP15,   1 },
    { "Line Spacing: 2",   CMD_OPT_SP2,    1 }
};

static const geos_fmenu_item_t s_m_page[] = {
    { "Next Page (PgDn)",  CMD_PG_NEXT,    1 },
    { "Prev Page (PgUp)",  CMD_PG_PREV,    1 },
    { "Goto Page...",      CMD_PG_GOTO,    1 },
    { 0,                   0,              0 },
    { "Clear Page",        CMD_PG_CLEAR,   1 }
};

static const geos_fmenu_item_t s_m_font[] = {
    { "BSW   (9pt Sans)",  CMD_FNT_BSW,    1 },
    { "Roma  (9pt Serif)", CMD_FNT_ROMA,   1 },
    { "Mono  (9pt Fixed)", CMD_FNT_MONO,   1 },
    { "Title (14pt Bold)", CMD_FNT_TITLE,  1 }
};

static const geos_fmenu_item_t s_m_style[] = {
    { "Plain Text",     CMD_STY_PLAIN,   1 },
    { "Bold  (Ctrl+B)", CMD_STY_BOLD,    1 },
    { "Italic",         CMD_STY_ITALIC,  1 },
    { "Underline",      CMD_STY_UNDER,   1 },
    { "Outline",        CMD_STY_OUTLINE, 1 },
    { 0,                0,               0 },
    { "Align Left",     CMD_ALN_LEFT,    1 },
    { "Align Center",   CMD_ALN_CENTER,  1 },
    { "Align Right",    CMD_ALN_RIGHT,   1 },
    { "Align Full",     CMD_ALN_FULL,    1 }
};

#define MENU_COUNT 7
static geos_fmenu_t s_menus[MENU_COUNT] = {
    { "geos",    0, 0, 3, s_m_app   },
    { "file",    0, 0, 7, s_m_file  },
    { "edit",    0, 0, 7, s_m_edit  },
    { "options", 0, 0, 5, s_m_opt   },
    { "page",    0, 0, 5, s_m_page  },
    { "font",    0, 0, 4, s_m_font  },
    { "style",   0, 0,10, s_m_style }
};

/* =========================================================================
 * VLIR Page Serialization (Rec page*2 = Text+Attrs, Rec page*2+1 = Photo)
 * ========================================================================= */
static int save_page_to_vlir(const char *path, uint8_t pg) {
    uint16_t i, off = 0;

    if (os_file_size(path) < VLIR_HDR_SIZE) {
        if (g_api->vlir_create(path, VLIR_TYPE_WRITE, "geoWrite",
                               "geoWrite Rich VLIR Document",
                               g_api->get_icon(ICON_TEXT)) != 0) {
            return -1;
        }
    }

    s_io_buf[0] = (uint8_t)(s_len_doc & 0xFF);
    s_io_buf[1] = (uint8_t)(s_len_doc >> 8);
    off = 2;
    for (i = 0; i < s_len_doc; i++) s_io_buf[off++] = (uint8_t)s_text[i];
    for (i = 0; i < s_len_doc; i++) s_io_buf[off++] = s_attr[i];

    if (g_api->vlir_write_record(path, (uint8_t)(pg * 2), (const void __far *)s_io_buf, off) != 0) {
        return -1;
    }

    if (s_photo_w > 0 && s_photo_h > 0 && s_photo_bytes > 0) {
        uint8_t hdr[4];
        hdr[0] = (uint8_t)(s_photo_w & 0xFF); hdr[1] = (uint8_t)(s_photo_w >> 8);
        hdr[2] = (uint8_t)(s_photo_h & 0xFF); hdr[3] = (uint8_t)(s_photo_h >> 8);
        /* Pack header + bits into s_io_buf if fits, else truncate safely */
        {
            uint16_t pb = s_photo_bytes;
            if (pb + 4 > sizeof(s_io_buf)) pb = (uint16_t)(sizeof(s_io_buf) - 4);
            for (i = 0; i < 4; i++) s_io_buf[i] = hdr[i];
            for (i = 0; i < pb; i++) s_io_buf[4 + i] = s_photo_bits[i];
            g_api->vlir_write_record(path, (uint8_t)(pg * 2 + 1),
                                     (const void __far *)s_io_buf, (uint16_t)(4 + pb));
        }
    } else {
        g_api->vlir_write_record(path, (uint8_t)(pg * 2 + 1), (const void __far *)s_io_buf, 0);
    }
    return 0;
}

static void load_page_from_vlir(const char *path, uint8_t pg) {
    int rd;
    uint16_t i;

    s_len_doc = 0; s_cur = 0; s_anchor = 0;
    s_photo_w = 0; s_photo_h = 0; s_photo_bytes = 0;

    if (!path || !path[0] || os_file_size(path) < VLIR_HDR_SIZE) return;

    rd = g_api->vlir_read_record(path, (uint8_t)(pg * 2), (void __far *)s_io_buf, sizeof(s_io_buf));
    if (rd >= 2) {
        uint16_t n = (uint16_t)s_io_buf[0] | ((uint16_t)s_io_buf[1] << 8);
        if (n >= GW_MAX_CHARS) n = GW_MAX_CHARS - 1;
        if ((int)(2 + n * 2) <= rd) {
            s_len_doc = n;
            for (i = 0; i < n; i++) s_text[i] = (char)s_io_buf[2 + i];
            for (i = 0; i < n; i++) s_attr[i] = s_io_buf[2 + n + i];
            s_text[n] = '\0';
            s_cur = n;
            s_anchor = n;
        }
    }

    rd = g_api->vlir_read_record(path, (uint8_t)(pg * 2 + 1), (void __far *)s_io_buf, sizeof(s_io_buf));
    if (rd > 4) {
        s_photo_w = (uint16_t)s_io_buf[0] | ((uint16_t)s_io_buf[1] << 8);
        s_photo_h = (uint16_t)s_io_buf[2] | ((uint16_t)s_io_buf[3] << 8);
        s_photo_bytes = (uint16_t)(rd - 4);
        if (s_photo_bytes > GW_PHOTO_MAX) s_photo_bytes = GW_PHOTO_MAX;
        for (i = 0; i < s_photo_bytes; i++) s_photo_bits[i] = s_io_buf[4 + i];
    }
}

/* =========================================================================
 * Editing & Formatting Helpers
 * ========================================================================= */
static void gw_delete_selection(void) {
    uint16_t s0 = (s_cur < s_anchor) ? s_cur : s_anchor;
    uint16_t s1 = (s_cur > s_anchor) ? s_cur : s_anchor;
    uint16_t diff = s1 - s0;
    uint16_t i;
    if (!diff) return;
    for (i = s0; i + diff <= s_len_doc; i++) {
        s_text[i] = s_text[i + diff];
        s_attr[i] = s_attr[i + diff];
    }
    s_len_doc -= diff;
    s_cur = s0;
    s_anchor = s0;
    s_dirty = 1;
}

static void gw_insert_char(char ch, uint8_t attr) {
    uint16_t i;
    if (s_cur != s_anchor) gw_delete_selection();
    if (s_len_doc + 1 >= GW_MAX_CHARS) return;
    for (i = s_len_doc + 1; i > s_cur; i--) {
        s_text[i] = s_text[i - 1];
        s_attr[i] = s_attr[i - 1];
    }
    s_text[s_cur] = ch;
    s_attr[s_cur] = attr;
    s_cur++;
    s_len_doc++;
    s_anchor = s_cur;
    s_dirty = 1;
}

static void gw_apply_font(uint8_t fid) {
    s_cur_attr = (uint8_t)((s_cur_attr & ~0x03) | (fid & 0x03));
    if (s_cur != s_anchor) {
        uint16_t s0 = (s_cur < s_anchor) ? s_cur : s_anchor;
        uint16_t s1 = (s_cur > s_anchor) ? s_cur : s_anchor;
        uint16_t i;
        for (i = s0; i < s1; i++) {
            s_attr[i] = (uint8_t)((s_attr[i] & ~0x03) | (fid & 0x03));
        }
        s_dirty = 1;
    }
}

static void gw_toggle_style(uint8_t bit) {
    if (bit == 0) {
        s_cur_attr &= (uint8_t)~(STYLE_BOLD | STYLE_ITALIC | STYLE_UNDER | STYLE_OUTLINE);
    } else {
        s_cur_attr ^= bit;
    }
    if (s_cur != s_anchor) {
        uint16_t s0 = (s_cur < s_anchor) ? s_cur : s_anchor;
        uint16_t s1 = (s_cur > s_anchor) ? s_cur : s_anchor;
        uint16_t i;
        for (i = s0; i < s1; i++) {
            if (bit == 0) s_attr[i] &= (uint8_t)~(STYLE_BOLD | STYLE_ITALIC | STYLE_UNDER | STYLE_OUTLINE);
            else          s_attr[i] = (uint8_t)((s_attr[i] & ~bit) | (s_cur_attr & bit));
        }
        s_dirty = 1;
    }
}

static void gw_set_align(uint8_t align_bits) {
    uint16_t s0, s1, i;
    s_cur_attr = (uint8_t)((s_cur_attr & ~ALIGN_MASK) | (align_bits & ALIGN_MASK));
    if (s_cur != s_anchor) {
        s0 = (s_cur < s_anchor) ? s_cur : s_anchor;
        s1 = (s_cur > s_anchor) ? s_cur : s_anchor;
    } else {
        /* Apply to current paragraph */
        s0 = s_cur;
        while (s0 > 0 && s_text[s0 - 1] != '\n') s0--;
        s1 = s_cur;
        while (s1 < s_len_doc && s_text[s1] != '\n') s1++;
    }
    for (i = s0; i < s1; i++) {
        s_attr[i] = (uint8_t)((s_attr[i] & ~ALIGN_MASK) | (align_bits & ALIGN_MASK));
    }
    if (s1 > s0) s_dirty = 1;
}

/* =========================================================================
 * Multi-Font Document Rendering & Mouse Hit-Testing
 * ========================================================================= */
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

/* Measure one visual line starting at idx; returns end index and line width/height */
static uint16_t measure_line(uint16_t start, int16_t *out_w, int16_t *out_h) {
    int16_t lw = 0, lh = 9;
    uint16_t i = start;
    while (i < s_len_doc) {
        char c = s_text[i];
        int16_t cw, ch;
        if (c == '\n') { i++; break; }
        cw = fnt_char_w(s_attr[i], c);
        ch = fnt_height(s_attr[i]);
        if (lw + cw > TXT_W && i > start) break;
        lw += cw;
        if (ch > lh) lh = ch;
        i++;
    }
    *out_w = lw;
    *out_h = lh;
    return i;
}

static int16_t line_step_h(int16_t lh) {
    if (s_line_space == 1) return (int16_t)(lh + (lh >> 1) + 2);
    if (s_line_space == 2) return (int16_t)((lh << 1) + 2);
    return (int16_t)(lh + 2);
}

static int16_t line_start_x(uint8_t aln, int16_t lw) {
    if (aln == ALIGN_CENTER) return (int16_t)(TXT_X + ((TXT_W - lw) >> 1));
    if (aln == ALIGN_RIGHT)  return (int16_t)(TXT_X + (TXT_W - lw));
    return TXT_X;
}

static void draw_page_viewport_box(void);

static void gw_clamp_scroll(void) {
    if (s_scroll_y < 0) s_scroll_y = 0;
    if (s_scroll_y > A4_MAX_SCROLL) s_scroll_y = A4_MAX_SCROLL;
}

static void gw_ensure_caret_visible(void) {
    int16_t ly = 0;
    uint16_t idx = 0;
    int16_t target_y = 0, target_h = fnt_height(s_cur_attr);
    int16_t old_scroll = s_scroll_y;

    while (idx < s_len_doc) {
        int16_t lw, lh, step;
        uint16_t end = measure_line(idx, &lw, &lh);
        step = line_step_h(lh);
        if (s_cur >= idx && s_cur < end) {
            target_y = ly;
            target_h = lh;
            break;
        }
        ly += step;
        idx = end;
        if (end == s_len_doc && s_cur == s_len_doc) {
            if (s_len_doc > 0 && s_text[s_len_doc - 1] == '\n') {
                target_y = ly;
                target_h = fnt_height(s_cur_attr);
            } else {
                target_y = ly - step;
                target_h = lh;
            }
            break;
        }
    }

    if (target_y < s_scroll_y) s_scroll_y = target_y;
    else if (target_y + target_h > s_scroll_y + TXT_H - 4) {
        s_scroll_y = target_y + target_h - (TXT_H - 4);
    }
    gw_clamp_scroll();
    if (s_scroll_y != old_scroll) {
        draw_page_viewport_box();
    }
}

static uint16_t gw_hit_char(int16_t mx, int16_t my) {
    int16_t cy = TXT_Y - s_scroll_y;
    uint16_t idx = 0;
    while (idx < s_len_doc && cy < TXT_Y + TXT_H) {
        int16_t lw, lh, cx, step;
        uint16_t end = measure_line(idx, &lw, &lh);
        uint8_t aln = (idx < s_len_doc) ? ATTR_ALIGN(s_attr[idx]) : ALIGN_LEFT;
        step = line_step_h(lh);
        cx = line_start_x(aln, lw);
        if (my < cy + step) {
            uint16_t i;
            for (i = idx; i < end; i++) {
                if (s_text[i] == '\n') return i;
                {
                    int16_t cw = fnt_char_w(s_attr[i], s_text[i]);
                    if (mx < cx + (cw >> 1)) return i;
                    cx += cw;
                }
            }
            return (end > idx && s_text[end - 1] == '\n') ? (end - 1) : end;
        }
        cy += step;
        idx = end;
    }
    return s_len_doc;
}

static void render_page_body(void) {
    int16_t cy = TXT_Y - s_scroll_y;
    int16_t caret_x = TXT_X, caret_y = TXT_Y - s_scroll_y, caret_h = fnt_height(s_cur_attr);
    uint16_t s0 = (s_cur < s_anchor) ? s_cur : s_anchor;
    uint16_t s1 = (s_cur > s_anchor) ? s_cur : s_anchor;
    uint16_t idx = 0;
    uint8_t caret_placed = 0;

    g_api->rect_fill(PG_X, PG_Y, PG_W, PG_H, PAT_WHITE);

    while (idx < s_len_doc && cy < TXT_Y + TXT_H) {
        int16_t lw, lh, cx, step;
        uint16_t end = measure_line(idx, &lw, &lh);
        uint8_t aln = ATTR_ALIGN(s_attr[idx]);
        uint16_t i;
        int16_t spaces = 0, extra = 0, sp_rem = 0, sp_add = 0;
        uint8_t wrapped = (end < s_len_doc && s_text[end - 1] != '\n') ? 1 : 0;
        uint8_t visible = (cy + lh > PG_Y && cy < TXT_Y + TXT_H) ? 1 : 0;

        step = line_step_h(lh);
        cx = line_start_x(aln, lw);

        if (visible && aln == ALIGN_FULL && wrapped && lw < TXT_W) {
            for (i = idx; i < end; i++) {
                if (s_text[i] == ' ') spaces++;
            }
            if (spaces > 0) {
                extra = TXT_W - lw;
                sp_add = extra / spaces;
                sp_rem = extra % spaces;
            }
        }

        for (i = idx; i < end; i++) {
            if (i == s_cur) {
                caret_x = cx;
                caret_y = cy;
                caret_h = lh;
                caret_placed = 1;
            }
            if (s_text[i] == '\n') continue;
            {
                int16_t cw = fnt_char_w(s_attr[i], s_text[i]);
                if (visible) {
                    int16_t ch = fnt_height(s_attr[i]);
                    int16_t gy = cy + (lh - ch);
                    uint8_t inv = (i >= s0 && i < s1) ? 1 : 0;
                    fnt_draw_glyph(cx, gy, s_attr[i], s_text[i], inv);
                }
                cx += cw;
                if (s_text[i] == ' ' && spaces > 0) {
                    cx += sp_add;
                    if (sp_rem > 0) { cx++; sp_rem--; }
                }
            }
        }
        if (end == s_len_doc && s_cur == s_len_doc && !caret_placed) {
            if (s_len_doc > 0 && s_text[s_len_doc - 1] == '\n') {
                caret_x = line_start_x(ATTR_ALIGN(s_cur_attr), 0);
                caret_y = cy + step;
                caret_h = fnt_height(s_cur_attr);
            } else {
                caret_x = cx;
                caret_y = cy;
                caret_h = lh;
            }
            caret_placed = 1;
        }
        cy += step;
        idx = end;
    }

    if (s0 == s1 && caret_y >= PG_Y && caret_y + caret_h <= PG_Y + PG_H) {
        g_api->vline(caret_x, caret_y, caret_h, 0);
    }

    /* Draw inline PHOTO.SCR graphic below text if embedded on this page */
    if (s_photo_w > 0 && s_photo_h > 0 && cy + 4 >= PG_Y && cy + 4 < PG_Y + PG_H - 6) {
        int16_t avail_h = (PG_Y + PG_H - 6) - (cy + 2);
        int16_t ph = ((int16_t)s_photo_h > avail_h) ? avail_h : (int16_t)s_photo_h;
        int16_t pw = ((int16_t)s_photo_w > TXT_W - 24) ? (TXT_W - 24) : (int16_t)s_photo_w;
        int16_t px = TXT_X + ((TXT_W - pw) >> 1);
        if (ph > 4 && pw > 4) {
            g_api->rect_frame(px - 1, cy + 1, pw + 2, ph + 2, 0);
            g_api->blit_bitmap(px, cy + 2, pw, ph, (const uint8_t __far *)s_photo_bits, BLIT_COPY);
        }
    }

    draw_dog_ear(PG_X, PG_Y + PG_H - PG_DOG_SZ, PG_DOG_SZ);
    g_api->flush();
}

static const char *doc_title_short(void) {
    const char *p = s_doc_path, *last = s_doc_path;
    if (!s_doc_path[0]) return "Untitled";
    while (*p) {
        if (*p == '/' || *p == ':') last = p + 1;
        p++;
    }
    return last[0] ? last : "Untitled";
}

static void draw_page_viewport_box(void) {
    char pnum[8];
    int16_t pw, bar_y;

    g_api->rect_fill(s_pgbox_x, 0, 24, GEOS_MENU_BAR_H, PAT_WHITE);
    g_api->rect_frame(s_pgbox_x, 0, 24, GEOS_MENU_BAR_H, 0);
    u16_str((uint16_t)(s_page + 1), pnum);
    pw = g_api->text_width(pnum);
    g_api->draw_text(s_pgbox_x + ((24 - pw) >> 1), 4, pnum, 0);

    /* Black viewport indicator rectangle tracking vertical position on A4 page */
    bar_y = (int16_t)(1 + (s_scroll_y * 9) / A4_MAX_SCROLL);
    if (bar_y < 1) bar_y = 1;
    if (bar_y > 10) bar_y = 10;
    g_api->rect_invert(s_pgbox_x + 2, bar_y, 20, 3);
}

static void draw_top_bar_chrome(void) {
    int16_t menu_end, y;
    uint8_t i;

    g_api->menu_draw_bar(s_menus, MENU_COUNT, -1);

    /* Dashed vertical dividers between lowercase menus */
    for (i = 1; i < MENU_COUNT; i++) {
        int16_t dx = s_menus[i].x - 1;
        for (y = 2; y < GEOS_MENU_BAR_H - 2; y += 2) {
            g_api->putpixel(dx, y, 0);
        }
    }
    menu_end = s_menus[MENU_COUNT - 1].x + s_menus[MENU_COUNT - 1].w + 1;
    g_api->vline(menu_end, 0, GEOS_MENU_BAR_H, 0);

    /* Iconic C64 geoWrite A4 Page Viewport Box right next to menus */
    s_pgbox_x = menu_end + 1;
    draw_page_viewport_box();

    /* Gray desktop strip + Classic GEOS horizontal-striped document title tab */
    {
        int16_t gap_x = s_pgbox_x + 24;
        int16_t tx = gap_x + 6;
        int16_t tw = 564 - tx;
        int16_t ty = 1, th = 13;
        char tbuf[32];
        int16_t lw, lx;

        if (gap_x < 570) {
            g_api->rect_fill(gap_x, 0, 570 - gap_x, GEOS_MENU_BAR_H, PAT_GRAY50);
        }

        s_ncpy(tbuf, doc_title_short(), sizeof(tbuf) - 2);
        if (s_dirty) s_cat(tbuf, "*");
        lw = g_api->text_width(tbuf);
        lx = tx + ((tw - lw) >> 1);

        if (tw > 40) {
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
}

static void draw_tiny_check(int16_t x, int16_t y, uint8_t checked) {
    g_api->rect_fill(x, y, 8, 7, checked ? PAT_BLACK : PAT_WHITE);
    g_api->rect_frame(x, y, 8, 7, 0);
}

static void draw_ruler_bar(void) {
    int16_t x;
    uint8_t aln = ATTR_ALIGN(s_cur_attr);

    /* White ruler + justification/spacing bar (y = 14..32) */
    g_api->rect_fill(0, 14, GEOS_W, 19, PAT_WHITE);

    /* Row 1 (y = 14..22): Classic geoWrite Inch Ruler */
    g_api->hline(0, 22, GEOS_W, 0);
    for (x = 10; x < GEOS_W; x += 10) {
        int16_t rel = x - 10;
        if ((rel % 80) == 0 && rel > 0) {
            char d[2];
            d[0] = (char)('1' + (rel / 80));
            d[1] = '\0';
            g_api->vline(x, 15, 7, 0);
            g_api->draw_text(x + 3, 14, d, 0);
        } else if ((rel % 40) == 0) {
            g_api->vline(x, 18, 4, 0);
        } else if ((rel % 20) == 0) {
            g_api->vline(x, 20, 2, 0);
        } else {
            g_api->putpixel(x, 21, 0);
        }
    }
    /* Left & right margin markers on ruler */
    g_api->hline(TXT_X - 2, 15, 5, 0);
    g_api->vline(TXT_X, 15, 7, 0);
    g_api->hline(TXT_X + TXT_W - 2, 15, 5, 0);
    g_api->vline(TXT_X + TXT_W, 15, 7, 0);

    /* Row 2 (y = 23..32): Justification & Line Spacing checkboxes */
    g_api->draw_text(10,  24, "LEFT",   0); draw_tiny_check(42,  24, (uint8_t)(aln == ALIGN_LEFT));
    g_api->draw_text(58,  24, "CENTER", 0); draw_tiny_check(106, 24, (uint8_t)(aln == ALIGN_CENTER));
    g_api->draw_text(122, 24, "RIGHT",  0); draw_tiny_check(162, 24, (uint8_t)(aln == ALIGN_RIGHT));
    g_api->draw_text(178, 24, "FULL",   0); draw_tiny_check(210, 24, (uint8_t)(aln == ALIGN_FULL));
    g_api->draw_text(226, 24, "<- JUSTIFICATION", 0);

    g_api->draw_text(386, 24, "LINE SPACING ->", 0);
    g_api->draw_text(500, 24, "1",   0); draw_tiny_check(510, 24, (uint8_t)(s_line_space == 0));
    g_api->draw_text(528, 24, "1.5", 0); draw_tiny_check(550, 24, (uint8_t)(s_line_space == 1));
    g_api->draw_text(568, 24, "2",   0); draw_tiny_check(580, 24, (uint8_t)(s_line_space == 2));

    g_api->hline(0, 32, GEOS_W, 0);
}

static void draw_all(void) {
    draw_top_bar_chrome();
    draw_ruler_bar();
    render_page_body();
    g_api->bg_capture_all();
    g_api->flush();
}

static void flip_page(int8_t delta);

static int dispatch_cmd(uint16_t cmd) {
    switch (cmd) {
    case CMD_ABOUT:
        g_api->dlg_alert("About geoWrite",
                         "Native .GEO Word Processor (INT 0x60)",
                         "4 Fonts | Styles | VLIR Pages | PHOTO.SCR");
        break;
    case CMD_DA_NOTEPAD: g_api->da_notepad(0); break;
    case CMD_DA_CALC:    g_api->da_calculator(); break;
    case CMD_DA_SYSINFO: g_api->da_sysinfo(); break;
    case CMD_QUIT:       return 1;
    case CMD_FILE_NEW:
        s_len_doc = 0; s_cur = 0; s_anchor = 0; s_scroll_y = 0;
        s_photo_w = 0; s_photo_h = 0; s_photo_bytes = 0;
        s_doc_path[0] = '\0'; s_page = 0; s_dirty = 0;
        draw_all();
        break;
    case CMD_FILE_OPEN:
        {
            char p[80];
            if (s_doc_path[0]) s_ncpy(p, s_doc_path, sizeof(p));
            else geos_path("DOC.VLR", p, sizeof(p));
            if (g_api->dlg_input("Open Document", "VLIR (.VLR) path:", p, sizeof(p)) && p[0]) {
                s_ncpy(s_doc_path, p, sizeof(s_doc_path));
                s_page = 0; s_dirty = 0; s_scroll_y = 0;
                load_page_from_vlir(s_doc_path, s_page);
                draw_all();
            }
        }
        break;
    case CMD_FILE_SAVE:
        if (!s_doc_path[0]) {
            geos_path("DOC.VLR", s_doc_path, sizeof(s_doc_path));
            if (!g_api->dlg_input("Save Document", "Save as (.VLR):", s_doc_path, sizeof(s_doc_path))) {
                s_doc_path[0] = '\0';
                break;
            }
        }
        if (save_page_to_vlir(s_doc_path, s_page) == 0) {
            s_dirty = 0;
            draw_all();
            g_api->dlg_alert("Saved", "Saved VLIR document page:", s_doc_path);
        } else g_api->dlg_alert("Save Failed", "Could not write file:", s_doc_path);
        break;
    case CMD_FILE_SAVEAS:
        {
            char p[80];
            if (s_doc_path[0]) s_ncpy(p, s_doc_path, sizeof(p));
            else geos_path("DOC.VLR", p, sizeof(p));
            if (g_api->dlg_input("Save As", "VLIR (.VLR) path:", p, sizeof(p)) && p[0]) {
                s_ncpy(s_doc_path, p, sizeof(s_doc_path));
                if (save_page_to_vlir(s_doc_path, s_page) == 0) {
                    s_dirty = 0; draw_all();
                    g_api->dlg_alert("Saved", "Saved VLIR document:", s_doc_path);
                } else g_api->dlg_alert("Save Failed", "Could not write file:", s_doc_path);
            }
        }
        break;
    case CMD_FILE_EXPTXT:
        {
            char p[80]; geos_path("DOC.TXT", p, sizeof(p));
            if (g_api->dlg_input("Export Plain Text", "Output .TXT path:", p, sizeof(p)) && p[0]) {
                if (os_file_write(p, (const void __far *)s_text, s_len_doc) == s_len_doc)
                    g_api->dlg_alert("Exported", "Wrote plain text file:", p);
                else g_api->dlg_alert("Export Failed", "Could not write:", p);
            }
        }
        break;
    case CMD_FILE_IMPTXT:
        {
            char p[80]; geos_path("DOC.TXT", p, sizeof(p));
            if (g_api->dlg_input("Import Plain Text", "Input .TXT path:", p, sizeof(p)) && p[0]) {
                uint16_t rd = os_file_read(p, (void __far *)s_text, GW_MAX_CHARS - 1);
                uint16_t i;
                s_len_doc = rd;
                s_text[rd] = '\0';
                for (i = 0; i < rd; i++) s_attr[i] = s_cur_attr;
                s_cur = rd; s_anchor = rd; s_dirty = 1;
                draw_all();
            }
        }
        break;
    case CMD_EDIT_CUT:
    case CMD_EDIT_COPY:
        {
            uint16_t s0 = (s_cur < s_anchor) ? s_cur : s_anchor;
            uint16_t s1 = (s_cur > s_anchor) ? s_cur : s_anchor;
            if (s0 == s1) { s0 = 0; s1 = s_len_doc; }
            if (s1 > s0) {
                g_api->scrap_write_text(s_text + s0, (uint16_t)(s1 - s0));
                if (cmd == CMD_EDIT_CUT) {
                    s_anchor = s0; s_cur = s1;
                    gw_delete_selection();
                    render_page_body();
                }
            }
        }
        break;
    case CMD_EDIT_PASTE:
        {
            char tmp[256];
            int rd = g_api->scrap_read_text(tmp, sizeof(tmp));
            if (rd > 0) {
                int j;
                for (j = 0; j < rd; j++) gw_insert_char(tmp[j], s_cur_attr);
                render_page_body();
            }
        }
        break;
    case CMD_EDIT_SELALL:
        s_anchor = 0; s_cur = s_len_doc;
        render_page_body();
        break;
    case CMD_EDIT_PPHOTO:
        {
            uint16_t pw = 0, ph = 0;
            int rd = g_api->scrap_read_photo(&pw, &ph, (uint8_t __far *)s_photo_bits, GW_PHOTO_MAX);
            if (rd > 0 && pw > 0 && ph > 0) {
                s_photo_w = pw; s_photo_h = ph; s_photo_bytes = (uint16_t)rd;
                s_dirty = 1;
                render_page_body();
            } else {
                g_api->dlg_alert("PHOTO.SCR", "PHOTO.SCR is empty.", "Copy a graphic in geoPaint first!");
            }
        }
        break;
    case CMD_EDIT_CPHOTO:
        s_photo_w = 0; s_photo_h = 0; s_photo_bytes = 0;
        s_dirty = 1;
        render_page_body();
        break;
    case CMD_OPT_WCOUNT:
        {
            uint16_t i, words = 0;
            uint8_t in_w = 0;
            char l1[40], num[8];
            for (i = 0; i < s_len_doc; i++) {
                char c = s_text[i];
                if (c == ' ' || c == '\n' || c == '\t') in_w = 0;
                else if (!in_w) { in_w = 1; words++; }
            }
            s_cpy(l1, "Words: "); u16_str(words, num); s_cat(l1, num);
            s_cat(l1, "  |  Chars: "); u16_str(s_len_doc, num); s_cat(l1, num);
            g_api->dlg_alert("Word Count", l1, "Current page statistics");
        }
        break;
    case CMD_OPT_SP1:     s_line_space = 0; draw_all(); break;
    case CMD_OPT_SP15:    s_line_space = 1; draw_all(); break;
    case CMD_OPT_SP2:     s_line_space = 2; draw_all(); break;
    case CMD_PG_NEXT:     flip_page(1);  break;
    case CMD_PG_PREV:     flip_page(-1); break;
    case CMD_PG_GOTO:
        {
            char p[8];
            u16_str((uint16_t)(s_page + 1), p);
            if (g_api->dlg_input("Goto Page", "Page number (1-16):", p, sizeof(p)) && p[0]) {
                uint16_t n = 0;
                const char *q = p;
                while (*q >= '0' && *q <= '9') { n = (uint16_t)(n * 10 + (*q - '0')); q++; }
                if (n >= 1 && n <= GW_MAX_PAGES) {
                    if (s_dirty && s_doc_path[0]) { save_page_to_vlir(s_doc_path, s_page); s_dirty = 0; }
                    s_page = (uint8_t)(n - 1);
                    s_scroll_y = 0;
                    load_page_from_vlir(s_doc_path, s_page);
                    draw_all();
                }
            }
        }
        break;
    case CMD_PG_CLEAR:
        s_len_doc = 0; s_cur = 0; s_anchor = 0; s_scroll_y = 0;
        s_photo_w = 0; s_photo_h = 0; s_photo_bytes = 0;
        s_dirty = 1;
        draw_all();
        break;
    case CMD_FNT_BSW:     gw_apply_font(FONT_BSW);   draw_all(); break;
    case CMD_FNT_ROMA:    gw_apply_font(FONT_ROMA);  draw_all(); break;
    case CMD_FNT_MONO:    gw_apply_font(FONT_MONO);  draw_all(); break;
    case CMD_FNT_TITLE:   gw_apply_font(FONT_TITLE); draw_all(); break;
    case CMD_STY_PLAIN:   gw_toggle_style(0);             draw_all(); break;
    case CMD_STY_BOLD:    gw_toggle_style(STYLE_BOLD);    draw_all(); break;
    case CMD_STY_ITALIC:  gw_toggle_style(STYLE_ITALIC);  draw_all(); break;
    case CMD_STY_UNDER:   gw_toggle_style(STYLE_UNDER);   draw_all(); break;
    case CMD_STY_OUTLINE: gw_toggle_style(STYLE_OUTLINE); draw_all(); break;
    case CMD_ALN_LEFT:    gw_set_align(ALIGN_LEFT);   draw_all(); break;
    case CMD_ALN_CENTER:  gw_set_align(ALIGN_CENTER); draw_all(); break;
    case CMD_ALN_RIGHT:   gw_set_align(ALIGN_RIGHT);  draw_all(); break;
    case CMD_ALN_FULL:    gw_set_align(ALIGN_FULL);   draw_all(); break;
    }
    return 0;
}

static void flip_page(int8_t delta) {
    if (s_dirty && s_doc_path[0]) {
        save_page_to_vlir(s_doc_path, s_page);
        s_dirty = 0;
    }
    if (delta > 0) s_page = (uint8_t)((s_page + 1) % GW_MAX_PAGES);
    else           s_page = s_page ? (uint8_t)(s_page - 1) : (GW_MAX_PAGES - 1);
    s_scroll_y = 0;
    load_page_from_vlir(s_doc_path, s_page);
    draw_all();
}

void app_main(void) {
    const char *args = os_get_args();
#ifdef GEOS_SELF_TEST
    uint8_t self_test = 0;
#endif

    g_api = geos_api_connect();
    if (!g_api) {
        os_puts("GEOWRITE.GEO requires hobbyOS GEOS (run 'geos').\n");
        os_exit(1);
    }

    load_all_fonts();
    s_doc_path[0] = '\0';

#ifdef GEOS_SELF_TEST
    if (args && args[0] == '/' && (args[1] == 't' || args[1] == 'T')) {
        self_test = 1;
    } else
#endif
    if (args && args[0]) {
        s_ncpy(s_doc_path, args, sizeof(s_doc_path));
        load_page_from_vlir(s_doc_path, 0);
    } else {
        /* Default welcome page showcasing all 4 fonts & styles! */
        const char *h1 = "hobbyOS geoWrite\n";
        const char *b1 = "Desktop publishing in 16-bit real mode.\n";
        const char *b2 = "Mix BSW, Roma serif, Mono code, and Title headings!\n";
        const char *b3 = "Paste PHOTO.SCR artwork from geoPaint (F9 to switch).";
        uint16_t i;
        for (i = 0; h1[i]; i++) gw_insert_char(h1[i], FONT_TITLE | ALIGN_CENTER);
        for (i = 0; b1[i]; i++) gw_insert_char(b1[i], FONT_ROMA | STYLE_ITALIC);
        for (i = 0; b2[i]; i++) gw_insert_char(b2[i], FONT_BSW);
        for (i = 0; b3[i]; i++) gw_insert_char(b3[i], FONT_MONO);
        s_dirty = 0;
    }

    g_api->menu_layout(s_menus, MENU_COUNT);
    draw_all();
    g_api->cursor_show();

#ifdef GEOS_SELF_TEST
    if (self_test) {
        char tp[80];
        uint8_t f;
        for (f = 0; f < FONT_COUNT; f++) {
            if (!s_fnt_loaded[f]) { g_api->app_exit(1); }
        }
        geos_path("WTEST.VLR", tp, sizeof(tp));
        gw_insert_char('H', FONT_TITLE | STYLE_BOLD);
        gw_insert_char('i', FONT_ROMA | STYLE_ITALIC);
        gw_insert_char('!', FONT_MONO | STYLE_UNDER);
        render_page_body();
        if (save_page_to_vlir(tp, 0) != 0) { g_api->app_exit(1); }
        s_len_doc = 0;
        load_page_from_vlir(tp, 0);
        os_file_delete(tp);
        if (s_len_doc != 3 || s_text[0] != 'H' || s_text[2] != '!') {
            g_api->app_exit(1);
        }
        g_api->cursor_hide();
        g_api->app_exit(0);
    }
#endif

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0, rclick = 0, btns = 0, shift;
        int16_t mx = 0, my = 0;

        g_api->input_poll(&key, &click, &rclick, &mx, &my, &btns);
        shift = (os_keyb_state(0x2A) || os_keyb_state(0x36)) ? 1 : 0;

        if (key == KEY_ESC) break;
        if (key == KEY_F10) {
            uint16_t cmd = g_api->menu_track(s_menus, MENU_COUNT, 0);
            draw_top_bar_chrome();
            g_api->flush();
            if (cmd && dispatch_cmd(cmd)) break;
        } else if (key == KEY_CTRL_A) { dispatch_cmd(CMD_EDIT_SELALL); }
        else if (key == KEY_CTRL_C)   { dispatch_cmd(CMD_EDIT_COPY); }
        else if (key == KEY_CTRL_X)   { dispatch_cmd(CMD_EDIT_CUT); }
        else if (key == KEY_CTRL_V)   { dispatch_cmd(CMD_EDIT_PASTE); }
        else if (key == 2)            { dispatch_cmd(CMD_STY_BOLD); }  /* Ctrl+B */
        else if (key == 21)           { dispatch_cmd(CMD_STY_UNDER); } /* Ctrl+U */
        else if (key == KEY_PGDN)     { flip_page(1); }
        else if (key == KEY_PGUP)     { flip_page(-1); }
        else if (key == KEY_UP) {
            s_scroll_y -= 16;
            gw_clamp_scroll();
            draw_page_viewport_box();
            render_page_body();
        } else if (key == KEY_DOWN) {
            s_scroll_y += 16;
            gw_clamp_scroll();
            draw_page_viewport_box();
            render_page_body();
        } else if (key == KEY_LEFT) {
            if (s_cur > 0) s_cur--;
            if (!shift) s_anchor = s_cur;
            gw_ensure_caret_visible();
            render_page_body();
        } else if (key == KEY_RIGHT) {
            if (s_cur < s_len_doc) s_cur++;
            if (!shift) s_anchor = s_cur;
            gw_ensure_caret_visible();
            render_page_body();
        } else if (key == KEY_HOME) {
            s_cur = 0;
            if (!shift) s_anchor = s_cur;
            gw_ensure_caret_visible();
            render_page_body();
        } else if (key == KEY_END) {
            s_cur = s_len_doc;
            if (!shift) s_anchor = s_cur;
            gw_ensure_caret_visible();
            render_page_body();
        } else if (key == KEY_BACKSPACE) {
            if (s_cur != s_anchor) {
                gw_delete_selection();
                gw_ensure_caret_visible();
                render_page_body();
            } else if (s_cur > 0) {
                uint16_t i;
                for (i = s_cur - 1; i < s_len_doc; i++) {
                    s_text[i] = s_text[i + 1];
                    s_attr[i] = s_attr[i + 1];
                }
                s_cur--; s_len_doc--; s_anchor = s_cur; s_dirty = 1;
                gw_ensure_caret_visible();
                render_page_body();
            }
        } else if (key == KEY_DEL) {
            if (s_cur != s_anchor) {
                gw_delete_selection();
                gw_ensure_caret_visible();
                render_page_body();
            } else if (s_cur < s_len_doc) {
                uint16_t i;
                for (i = s_cur; i < s_len_doc; i++) {
                    s_text[i] = s_text[i + 1];
                    s_attr[i] = s_attr[i + 1];
                }
                s_len_doc--; s_dirty = 1;
                gw_ensure_caret_visible();
                render_page_body();
            }
        } else if (key == KEY_ENTER) {
            gw_insert_char('\n', s_cur_attr);
            gw_ensure_caret_visible();
            render_page_body();
        } else if (key >= 32 && key <= 126) {
            gw_insert_char((char)key, s_cur_attr);
            gw_ensure_caret_visible();
            render_page_body();
        }

        if (click || rclick) {
            /* Top Menu Bar & A4 Page Viewport Box */
            if (my < GEOS_MENU_BAR_H) {
                if (click && pt_in(mx, my, s_pgbox_x, 0, 24, GEOS_MENU_BAR_H)) {
                    /* Click or drag vertically inside A4 page box to scroll viewport */
                    while (1) {
                        int16_t rel = my - 2;
                        int16_t nscroll;
                        if (rel < 0) rel = 0;
                        if (rel > 9) rel = 9;
                        nscroll = (int16_t)((rel * A4_MAX_SCROLL) / 9);
                        if (nscroll != s_scroll_y) {
                            s_scroll_y = nscroll;
                            draw_page_viewport_box();
                            render_page_body();
                        }
                        if (!g_api->has_hw_mouse || !(btns & 1)) break;
                        g_api->input_poll(0, 0, 0, &mx, &my, &btns);
                    }
                    continue;
                }
                if (click) {
                    uint8_t i;
                    for (i = 0; i < MENU_COUNT; i++) {
                        if (mx >= s_menus[i].x && mx < s_menus[i].x + s_menus[i].w) {
                            uint16_t cmd = g_api->menu_track(s_menus, MENU_COUNT, (int8_t)i);
                            draw_top_bar_chrome();
                            g_api->flush();
                            if (cmd && dispatch_cmd(cmd)) goto quit_write;
                            break;
                        }
                    }
                }
                continue;
            }
            /* Ruler: Justification & Line Spacing checkboxes (y = 22..32) */
            if (click && my >= 22 && my <= 32) {
                if (pt_in(mx, my, 8,   22, 46, 11)) { gw_set_align(ALIGN_LEFT);   draw_all(); }
                else if (pt_in(mx, my, 56,  22, 62, 11)) { gw_set_align(ALIGN_CENTER); draw_all(); }
                else if (pt_in(mx, my, 120, 22, 54, 11)) { gw_set_align(ALIGN_RIGHT);  draw_all(); }
                else if (pt_in(mx, my, 176, 22, 46, 11)) { gw_set_align(ALIGN_FULL);   draw_all(); }
                else if (pt_in(mx, my, 496, 22, 26, 11)) { s_line_space = 0; draw_all(); }
                else if (pt_in(mx, my, 524, 22, 38, 11)) { s_line_space = 1; draw_all(); }
                else if (pt_in(mx, my, 564, 22, 28, 11)) { s_line_space = 2; draw_all(); }
                continue;
            }
            /* Dog-ear page flip corner */
            if (pt_in(mx, my, PG_X, PG_Y + PG_H - PG_DOG_SZ, PG_DOG_SZ, PG_DOG_SZ)) {
                flip_page(rclick ? -1 : 1);
                continue;
            }
            /* Click & drag inside full-width page sheet to place caret / select text */
            if (click && pt_in(mx, my, PG_X, PG_Y, PG_W, PG_H)) {
                s_cur = gw_hit_char(mx, my);
                s_anchor = s_cur;
                render_page_body();
                while (g_api->has_hw_mouse && (btns & 1)) {
                    uint16_t ncur;
                    g_api->input_poll(0, 0, 0, &mx, &my, &btns);
                    ncur = gw_hit_char(mx, my);
                    if (ncur != s_cur) {
                        s_cur = ncur;
                        render_page_body();
                    }
                }
            }
        }
    }

quit_write:
    g_api->cursor_hide();
    g_api->app_exit(0);
}
